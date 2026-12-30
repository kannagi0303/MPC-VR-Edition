/*
* (C) 2018-2026 see Authors.txt
*
* This file is part of MPC-BE.
*
* MPC-BE is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 3 of the License, or
* (at your option) any later version.
*
* MPC-BE is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
*/

#include "stdafx.h"
#include "Edition/StartupTiming.h"
#include "Helper.h"
#include "Times.h"
#include "DX11VideoProcessor.h"
#include "VideoRenderer.h"
#include "Edition/VideoFrame.h"
#include "Edition/SettingsRegistry.h"
#include "Edition/ControlVideoState.h"
#include "Edition/OptionalColorWork.h"
#include "../../../LivePreview.h"
#include "../../../ControlStatus.h"
#include <utility>

namespace {
// The completed pool and the producer's color scratch both own private
// D3D11 textures. When their complete descriptors match, transfer the
// finished pixels by exchanging the wrappers (texture AND SRV), not by
// copying those pixels into a second allocation. Never adopt a shared,
// partial, already-published or foreign surface.
bool TryAdoptCompletedColorOutput(Tex2D_t& target, Tex2D_t& scratch,
    ID3D11Texture2D* corrected, ID3D11Texture2D* renderTarget,
    const CRect& picture, bool videoOnly, uint64_t fence, uint64_t readFence)
{
    const auto& a = target.desc;
    const auto& b = scratch.desc;
    if (!videoOnly || fence || readFence || !target.pTexture || !scratch.pTexture ||
        !target.pShaderResource || !scratch.pShaderResource ||
        target.pTexture.p != renderTarget || corrected != scratch.pTexture.p ||
        target.pTexture.p == scratch.pTexture.p ||
        target.type != Tex2D_DefaultShaderRTarget || scratch.type != target.type ||
        a.Format != DXGI_FORMAT_B8G8R8A8_UNORM || a.Format != b.Format ||
        !a.Width || !a.Height || a.Width != b.Width || a.Height != b.Height ||
        picture != CRect(0, 0, a.Width, a.Height) ||
        a.MipLevels != 1 || b.MipLevels != 1 || a.ArraySize != 1 || b.ArraySize != 1 ||
        a.SampleDesc.Count != 1 || b.SampleDesc.Count != 1 ||
        a.SampleDesc.Quality != 0 || b.SampleDesc.Quality != 0 ||
        a.Usage != D3D11_USAGE_DEFAULT || b.Usage != D3D11_USAGE_DEFAULT ||
        a.BindFlags != (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET) ||
        b.BindFlags != a.BindFlags || a.CPUAccessFlags || b.CPUAccessFlags ||
        a.MiscFlags || b.MiscFlags) return false;
    std::swap(target, scratch);
    return true;
}
}

void CDX11VideoProcessor::CancelStartupPrime()
{
    m_startupPresented = false;
    m_srPrimeAttempted = false;
    m_dlssSR.CancelPrewarm();
}

bool CDX11VideoProcessor::CanPrimeSr(REFERENCE_TIME sourceTime)
{
    vrstartup::Mark(vrstartup::PrimeCheck);
    if (m_srPrimeAttempted || !m_startupPresented || m_fastShutdown ||
        m_resizePending || m_pFilter->m_Stepping ||
        m_pFilter->m_completedSegmentRate != 1.0 || m_completedPresentFairness.Active() ||
        !m_completedBatches.empty() || !m_mfg.HasWarmupJob() ||
        !CDepth::SharedMotionShadersReady()) return false;

    // Only read existing timing and fence state. Never move a deadline,
    // claim a present permit or wait for the queue to fill for speculative SR.
    CRefTime stream;
    if (FAILED(m_pFilter->StreamTime(stream))) return false;
    const auto done = m_completedFence ? m_completedFence->GetCompletedValue() : 0;
    if (done == UINT64_MAX || done > m_completedFenceValue) return false;
    vrstartup::Mark(vrstartup::PrimeSlack);
    if (m_completedFrames.empty())
        return edition::color_work::MayPrime(sourceTime + m_rtVideoDelay -
            REFERENCE_TIME(stream) - 30'000, m_completedFenceValue - done);
    if (!m_completedFence) return false;
    const auto& head = m_completedFrames.front();
    if (head.fence > done) return false;
    const auto lead = REFERENCE_TIME((std::max)(1.5, m_completedDisplayPacing.LeadMs()) * 10'000);
    return edition::color_work::MayPrime(head.due - REFERENCE_TIME(stream) -
        CompletedBackBufferLead(head, lead), m_completedFenceValue - done);
}

struct CMpcVideoRenderer::LiveColorReader {
    EditionStatus::Writer status{0};
    uint64_t generated = 0, lastGenerated = 0;
    int startupPreview = -1;
    EditionControl::Reader control{0};
    EditionControl::Reader generationReader{0};
    edition::control::Generation generation;
    edition::control::RoutingState routing;
    edition::control::SavedEdits saved;
    DWORD previewMask = 0;
    EditionLive::Reader reader{0};
    EditionLive::StatisticsReader statistics;
    EditionLive::StatisticsReader overlay{L"Local\\MPCEdition.DepthOverlay.v1"};
    unsigned pendingDepth = 0; // zero = no change, otherwise ZIPDEPTH + 1
    unsigned previewDepthRoute = 0;
    bool previewDepth = false;
    EditionLive::StatisticsReader osd{L"Local\\MPCEdition.Osd.v1"};
};

std::shared_ptr<CMpcVideoRenderer::LiveColorReader> CMpcVideoRenderer::OpenLiveColorReader() noexcept
{
    try { return std::make_shared<LiveColorReader>(); }
    catch (...) { return {}; } // Preview is optional even under memory pressure.
}

void CMpcVideoRenderer::ControlCenterSnapshot(Settings_t& snapshot, DWORD& color, DWORD& memory,
    DWORD& skin, DWORD& tone, DWORD& master)
{
    snapshot = m_Sets;
    bool enabled = m_enhancementEnabled;
    int levels[] = { m_requestedColorStrengths[0], m_requestedColorStrengths[1],
        m_requestedColorStrengths[2], m_requestedColorStrengths[3] };
    if (m_liveColor) m_liveColor->saved.merge(snapshot, enabled, levels);
    color = levels[0];
    memory = levels[1];
    skin = levels[2];
    tone = levels[3];
    master = enabled;
}

// The caller holds m_RendererLock. Only committed values enter a page snapshot.
int CMpcVideoRenderer::PageEnhancement(int index, bool editing)
{
    namespace cc = edition::control;
    constexpr cc::Field fields[] = { cc::Color, cc::Memory, cc::Skin, cc::Tone, cc::Master };
    Settings_t snapshot;
    DWORD values[5];
    ControlCenterSnapshot(snapshot, values[0], values[1], values[2], values[3], values[4]);
    if (editing && m_liveColor) m_liveColor->saved.release(fields[index]);
    return int(values[index]);
}

void CMpcVideoRenderer::AcceptPageSettings(const Settings_t& settings)
{
    Settings_t next = settings;
    if (m_liveColor) {
        m_liveColor->saved.accept(next, m_Sets);
        if (m_liveColor->routing.previewMask) m_liveColor->routing.pending = true;
    }
    m_Sets = next;
}

// No Configure/InitMediaType here: the decoder, VP input history and completed
// presentation queue must survive a CC edit. Keep the negotiated output format.
__declspec(noinline) void CDX11VideoProcessor::ApplyLiveRouting(const Settings_t& requested, bool resetMfg)
{
    const auto change = edition::control::GenerationChange::plan(
        m_mfg.FlowOnly(), m_mfg.RequestedPreset(), m_mfgProcessingMode, requested);
    const bool projected = m_pFilter->JvrProjectionRequested(requested);
    const int mode = requested.bDlssSR ? SUPERRES_DLSS_SR :
        (projected ? SUPERRES_Disable : requested.iVPSuperRes);
    const bool projectionChanged = projected != m_jvrFlatView;
    const bool scalingChanged = m_bVPScaling != requested.bVPScaling;
    const bool modeChanged = mode != m_iVPSuperRes;
    const bool srChanged = (mode == SUPERRES_DLSS_SR || m_iVPSuperRes == SUPERRES_DLSS_SR) &&
        (modeChanged || m_dlssSRSourceLimit != requested.iDlssSRSourceLimit || projectionChanged ||
         (change.order && m_mfgMultiplier));
    const bool pictureChanged = projectionChanged || scalingChanged || modeChanged || srChanged;
    if (!pictureChanged && !change.replace && !change.order) {
        // A preset saved for later while optical flow is running.
        m_mfg.SelectLiveBackend(requested.FlowOnly(), requested.MfgPreset());
        return;
    }

    if (pictureChanged || change.drain(m_mfgMultiplier)) {
        if (m_futureOriginal.ready) {
            DiscardEarlyOriginal(m_futureOriginal);
            m_futureOriginal = {};
        }
        FinishEarlyOriginal();
    }
    if (resetMfg && m_mfgMultiplier) {
        StopMfg(false);
        if (!change.replace && !m_mfg.Failed()) m_mfg.ResetHistory();
        m_mfgAutoEpoch = m_mfgAutoLastPts = -1;
        m_mfgInputModeKnown = false;
    }
    m_mfg.SelectLiveBackend(requested.FlowOnly(), requested.MfgPreset());
    if (change.replace || change.order) {
        m_mfgProcessingMode = requested.iMfgProcessingMode;
        m_liveMfgPreparation = m_startupHasPicture || m_startupPresented;
        m_mfgPostVsrBroken = false;
        if (change.engine) {
            auto& live = *m_pFilter->m_liveColor;
            live.pendingDepth = live.previewDepth ? live.previewDepthRoute :
                unsigned(edition::DepthModeFromSettings(requested)) + 1;
            if (requested.FlowOnly()) {
                m_useDepthMfg = false;
                if (!UsesDepthSr()) m_depth.StopLookahead();
            }
        }
    }
    if (srChanged) {
        m_srPrimeAttempted = false;
        m_dlssSR.CancelPrewarm();
        m_dlssSR.ResetHistory();
        m_dlssSRInputStatus = nullptr;
        m_liveSrPreparation = mode == SUPERRES_DLSS_SR && (m_startupHasPicture || m_startupPresented);
    }
    if (projectionChanged) {
        m_jvrFlatView = projected;
        m_depth.StopLookahead();
        m_depth.ResetHistory();
        ResetSvdLutHistory();
    }
    m_iVPSuperRes = mode;
    m_dlssSRSourceLimit = requested.iDlssSRSourceLimit;
    m_dlssSRDlaa = requested.bDlssSRDlaa;
    m_bVPScaling = requested.bVPScaling;
    if (pictureChanged || change.order) m_editionVsr = {};
    if (m_D3D11VP.IsReady() && (modeChanged || scalingChanged || projectionChanged)) {
        const bool allow = m_bVPScaling && mode != SUPERRES_DLSS_SR &&
            !(m_bACMEnabled && !m_bVPUseRTXVideoHDR && m_srcParams.CDepth == 8 &&
              m_D3D11OutputFmt != DXGI_FORMAT_B8G8R8A8_UNORM);
        m_bVPUseSuperRes = m_D3D11VP.SetSuperRes(allow ? mode : SUPERRES_Disable) == S_OK;
        if (scalingChanged) UpdateTexures();
    }
    if (m_bShowStats) UpdateStatsStatic();
}

// Under RendererLock, before admitting an original. The existing scheduler
// drains pending interpolation work; completed images keep their own PTS.
bool CDX11VideoProcessor::PollGenerationSwitch()
{
    auto& vr = *m_pFilter;
    if (!vr.m_liveColor || m_fastShutdown) return false;
    auto& live = *vr.m_liveColor;
    auto& state = live.generation;
    auto& route = live.routing;
    EditionControl::Frame frame;
    for (int i = 0; i < 2 && live.generationReader.poll(frame); ++i) {
        if (frame.mode && !edition::control::valid(frame)) frame = {};
        state.consume(frame, vr.m_Sets);
        route.consume(frame, vr.m_Sets);
        if (frame.mode != 2) break;
    }
    if (!state.pending && !state.preview && !route.pending) return false;
    const unsigned target = vr.m_Sets.bUseD3D11 ? state.requested : 0;
    const bool changeGeneration = (state.pending || state.preview) && m_mfgMultiplier != target;
    if ((changeGeneration || route.pending) && (!m_completedBatches.empty() || LegacyFramesPending())) return true;
    if (vr.m_playbackCancel.Capture()->Cancelled()) return false;
    if (changeGeneration) {
        // Same warm history reset used by the source-rate bypass. Keep the
        // GPU session resident so rapid changes do not unload NGX mid-play.
        if (m_mfgMultiplier) {
            StopMfg(false);
            if (!m_mfg.Failed()) m_mfg.ResetHistory();
            m_mfgInputModeKnown = false;
        }
        m_mfgMultiplier = target;
        m_mfgAutoEpoch = m_mfgAutoLastPts = -1;
    }
    state.pending = false;
    if (route.pending) {
        ApplyLiveRouting(route.effective(vr.m_Sets), !changeGeneration);
        route.pending = false;
    }
    return false;
}

// Original frames only. Do not rebuild VP/SR/MFG or the projection surfaces.
// Existing Live.v1/Stats readers still own color, depth and statistics.
void CDX11VideoProcessor::PollControlCenter()
{
    namespace cc = edition::control;
    auto& vr = *m_pFilter;
    if (!vr.m_liveColor) return;
    auto& live = *vr.m_liveColor;
    EditionControl::Frame frame;
    if (!live.control.poll(frame)) return;
    if (frame.mode && !cc::valid(frame)) {
        live.control.ack(frame, 2);
        frame = {};
    }
    const DWORD mask = frame.mode ? frame.changed : 0;
    live.startupPreview = frame.mode == 1 && (mask & cc::bit(cc::Startup)) ? int(frame.values[cc::Startup]) : -1;
    const DWORD refresh = live.previewMask | mask;
    live.previewMask = frame.mode == 1 ? mask & (cc::Display | cc::View) : 0;
    if (frame.mode == 2) {
        live.saved.observe(vr.m_Sets, vr.m_enhancementEnabled, vr.m_requestedColorStrengths);
        cc::displayAndView(vr.m_Sets, mask, frame.values);
        if (mask & cc::bit(cc::Startup))
            vr.m_Sets.bWaitForExtendedStartup = frame.values[cc::Startup] != 0;
    }
    if (refresh & (cc::Display | cc::View)) {
        auto effective = vr.m_Sets;
        cc::displayAndView(effective, live.previewMask, frame.values);
        if (refresh & cc::bit(cc::Corner))
            m_badgePosition.store(effective.BadgePosition(), std::memory_order_relaxed);
        if (refresh & cc::bit(cc::Logo))
            m_showStartupLogo.store(effective.ShowStartupLogo(), std::memory_order_relaxed);
        if (refresh & cc::View) ConfigureJvrProjection(effective);
    }

    unsigned status = 1;
    if ((mask & cc::GenerationRouting) && (!m_mfgMultiplier || MfgSourceMeetsDisplayRate() ||
        m_mfg.Failed() || m_mfgPresentFailed)) status = 2;
    if ((mask & cc::View) && !CanProjectJvr()) status = 2;
    if ((mask & cc::bit(cc::Projection)) && frame.values[cc::Projection] && !CanProjectJvr()) status = 2;
    if ((mask & cc::bit(cc::Vsr)) && frame.values[cc::Vsr] && !m_bVPUseSuperRes) status = 2;
    if ((mask & cc::bit(cc::Scaling)) && !m_D3D11VP.IsReady()) status = 2;
    if ((mask & cc::bit(cc::Sr)) && frame.values[cc::Sr] &&
        !CanDlssSRUpscale(ProcessingSourceRect(CanProjectJvr()), ProcessingRect(), CanProjectJvr())) status = 2;
    if ((mask & cc::bit(cc::Depth)) && int(frame.values[cc::Depth]) != ZIPDEPTH_Disable) {
        const auto route = int(frame.values[cc::Depth]);
        const bool sr = route != ZIPDEPTH_MfgOnly && m_iVPSuperRes == SUPERRES_DLSS_SR;
        const bool mfg = route != ZIPDEPTH_DlssSrOnly && !m_mfg.FlowOnly() &&
            m_mfgMultiplier && !MfgSourceMeetsDisplayRate() && MfgDepthSourceEligible();
        if (!sr && !mfg) status = 2;
    }
    if (mask & cc::bit(cc::Auto)) {
        const bool on = frame.values[cc::Auto] != 0;
        if (on != (m_mfgMultiplier != 0) ||
            (on && (MfgSourceMeetsDisplayRate() || m_mfg.Failed() || m_mfgPresentFailed))) status = 2;
        else if (status == 1) status = on ? 4 : 5;
    }
    if (mask & cc::Deferred) status = 3;
    live.control.ack(frame, status);
}

// RendererLock is already held. Only a committed snapshot changes the
// requested settings used by native SaveSettings. A cancel or an expired
// preview returns to the latest native values, including property-page edits.
void CDX11VideoProcessor::PollLiveColor()
{
    auto& vr = *m_pFilter;
    EditionLive::Frame update;
    if (!vr.m_liveColor || !vr.m_liveColor->reader.poll(update)) return;
    // Older CC versions leave the reserved depth word at zero.
    auto& live = *vr.m_liveColor;
    const unsigned route = update.values[5];
    if (update.mode && route >= 1 && route <= 4 && Settings_t::HasDepthBundle()) {
        live.pendingDepth = route;
        live.previewDepth = update.mode == 1;
        live.previewDepthRoute = live.previewDepth ? route : 0;
        if (update.mode == 2) edition::ApplyDepthMode(vr.m_Sets, int(route - 1));
    } else if (live.previewDepth) {
        live.previewDepth = false;
        live.pendingDepth = unsigned(edition::DepthModeFromSettings(vr.m_Sets)) + 1;
    }
    if (update.mode == 2) {
        vr.m_enhancementEnabled = update.values[0] != 0;
        for (unsigned i = 0; i < 4; ++i)
            vr.m_requestedColorStrengths[i] = static_cast<int>(update.values[i + 1]);
    }
    const bool preview = update.mode == 1;
    const bool enabled = preview ? update.values[0] != 0 : vr.m_enhancementEnabled;
    std::atomic_int* channels[] = {&vr.m_videoEnhancement, &vr.m_memoryColor, &vr.m_skinTone, &vr.m_adaptiveTone};
    for (unsigned i = 0; i < 4; ++i) {
        const int strength = preview ? static_cast<int>(update.values[i + 1]) : vr.m_requestedColorStrengths[i];
        const int value = enabled ? strength : 0;
        const int old = channels[i]->exchange(value);
        if ((old == 0) == (value == 0)) continue;
        // Invalidate stale analysis only on bypass transitions. Keep model,
        // queued output, presentation permits and deadlines intact.
        if (i == 0) ResetSvdLutTemporalQueue();
        if (i == 3) ResetAdaptiveTone();
    }
}

// Called on an original under RendererLock. Leave the running route in place
// while shader bytecode and the DirectML graph are being prepared. No flush,
// queue rebuild, synchronous worker teardown or change to playback timing.
void CDX11VideoProcessor::AdvanceLiveDepth(bool wantSr)
{
    const auto& reader = m_pFilter->m_liveColor;
    if (!reader || !reader->pendingDepth) return;
    const unsigned mode = reader->pendingDepth - 1;
    const bool sr = mode == ZIPDEPTH_Both || mode == ZIPDEPTH_DlssSrOnly;
    const bool mfg = !m_mfg.FlowOnly() && (mode == ZIPDEPTH_Both || mode == ZIPDEPTH_MfgOnly);
    const bool wasActive = UsesDepthSr() || UsesDepthMfg();
    const bool need = (sr && wantSr) || (mfg && m_mfgMultiplier &&
        !MfgSourceMeetsDisplayRate() && MfgDepthSourceEligible());
    if (need && !wasActive) {
        if (!CDepth::DepthShadersReady()) {
            CDepth::PrimeStartupShaders(true, false);
            return;
        }
        m_depth.Prepare(m_pDevice);
        if (m_depth.Loading()) return;
    }
    reader->pendingDepth = 0;
    if (sr != m_useDepthSr) m_dlssSR.ResetHistory();
    if (mfg != m_useDepthMfg) m_mfg.ResetDepthHistory();
    m_useDepthSr = sr;
    m_useDepthMfg = mfg;
    if (wasActive && !UsesDepthSr() && !UsesDepthMfg()) {
        m_depth.StopLookahead();
        m_depth.ResetHistory();
    }
}

// Called under RendererLock. Update just the display fields and the native
// save snapshot. Full Configure would also cancel warm-up and touch GPU state.
unsigned CDX11VideoProcessor::ReadOsdReplay()
{
    const auto& source = m_pFilter->m_liveColor;
    DWORD flags;
    if (!source || !source->osd.poll(flags) || (flags & 7u) > 4u) return 0;
    return 16u | flags; // distinct from no event, even when both marks are off
}

#include "DX11ControlStatus.inc"

void CDX11VideoProcessor::PollLiveStatistics()
{
    auto& vr = *m_pFilter;
    DWORD flags;
    if (!vr.m_liveColor) return;
    if (vr.m_liveColor->overlay.poll(flags) && flags <= 1 && Settings_t::HasDepthBundle()) {
        vr.m_Sets.bShowDepthOverlay = flags != 0;
        m_showDepthOverlay = flags != 0;
    }
    if (!vr.m_liveColor->statistics.poll(flags)) return;

    auto& sets = vr.m_Sets;
    sets.bShowStats = (flags & 1u) != 0;
    sets.bShowFeatureBadges = (flags & 2u) != 0;
    sets.bShowEditionDetails = (flags & 4u) != 0;
    sets.bShowMfgMotion = (flags & 8u) != 0;
    // Motion requires a retained MFG serial. Existing admission policy drains
    // already completed frames before switching to the motion overlay path.
    m_showMfgMotion = sets.bShowMfgMotion;
    const bool layoutChanged = m_showFeatureStatus.load(std::memory_order_relaxed) != sets.bShowFeatureBadges
        || m_showEditionDetails != sets.bShowEditionDetails;
    if (!layoutChanged && m_bShowStats == sets.bShowStats) return;
    m_showEditionDetails = sets.bShowEditionDetails;
    m_showFeatureStatus.store(sets.bShowFeatureBadges, std::memory_order_relaxed);
    m_bShowStats = sets.bShowStats;
    ResetStatisticsLayout();
    if (m_bShowStats) UpdateStatsStatic();
}

// Prepare source projection, buffered-frame routing and the target without
// changing renderer lock scopes or the native HDR/overlay/presentation order.
std::optional<HRESULT> CDX11VideoProcessor::PrepareEditionRender(edition::VideoFrame& frame,
	CComPtr<ID3D11Texture2D>& pBackBuffer, uint64_t& tick1, HRESULT& hr)
{
    // Once MPC-BE requests Stop/Flush, do not launch any new DLSS, depth,
    // LUT, or presentation work from the old source timeline.
    if (m_pFilter->m_playbackCancel.Capture()->Cancelled()) return S_OK;
	const int field = frame.field;
	const auto frameStartTime = frame.frameStartTime;
	const bool mfgConfigured = m_mfgMultiplier.load(std::memory_order_relaxed) >= 2;
	const bool mfgBypassed = mfgConfigured && MfgSourceMeetsDisplayRate();
	const bool mfgEnabledForRate = mfgConfigured && !mfgBypassed;
	if (field && mfgBypassed && m_mfgInputModeKnown) {
		// Scheduled input has drained legacy originals. Completed originals
		// already own their surfaces and retain their existing deadlines.
		StopMfg(false);
		if (!m_mfg.Failed()) m_mfg.ResetHistory();
		m_mfgAutoEpoch = m_mfgAutoLastPts = -1;
		m_mfgInputModeKnown = false;
	}

	// Buffered video-only frames apply the window size at presentation.
	if (!m_completingSample) {
		if (field || !m_completedLast) {
			const auto resizeHr = ApplyPendingWindowResize();
			if (FAILED(resizeHr)) return resizeHr;
		}
		UpdateProcessingResolution();
	}
	if (!field && m_completedLast && (!CanProjectJvr() || m_pFilter->m_filterState == State_Running ||
	    m_completedLast->pts != m_rtStart)) {
		return PresentCompletedVideo(*m_completedLast);
	}
	if (field && !m_completingSample && !CompletedFramesPending()) m_completedLast.reset();
	const bool detached = m_processingSize.cx > 0;
    if (!field && m_mfgLegacyFallbackActive && m_pFilter->m_filterState==State_Running &&
        !m_pFilter->m_bClockStalled && LegacyFramesPending()) return S_OK;
	if (!field && detached && mfgEnabledForRate && m_mfgInputModeKnown &&
	    !m_mfg.Failed() && !m_mfgPresentFailed && m_pFilter->m_filterState == State_Running) {
		// The presenter owns the current picture and will draw with the new window geometry.
		return S_OK;
	}
	const bool completedVideoOnly = m_completedTarget && m_completedTarget->videoOnly;
	if (field) {
		m_FieldDrawn = field;
	}
	const bool second = m_FieldDrawn == 2;
	const bool wantsProjection = CanProjectJvr() && !m_windowRect.IsRectEmpty() && !m_videoRect.IsRectEmpty();
	const CRect sourceRect = ProcessingSourceRect(wantsProjection);
	tick1 = GetPreciseTick();
	const auto projectionHr = wantsProjection ? PrepareJvrFrame(sourceRect, second) : S_FALSE;
	const bool projected = wantsProjection && SUCCEEDED(projectionHr);
	DLogIf(FAILED(projectionHr), L"JVR source preparation failed ({}); showing decoded source", HR2Str(projectionHr));
	const bool sourceReady = !wantsProjection || projected;
	const CRect frameSource = projected ? sourceRect : m_srcRect;
	const CRect outputPicture = m_completedTarget ? m_completedTarget->picture : PictureForPlayback(projected);
	const CRect processingRect = detached ? ProcessingRect() : outputPicture;
	if (m_completedTarget) m_completedTarget->projected = projected;

	if (m_completedTarget) {
		pBackBuffer = m_completedTarget->image.pTexture;
		m_completedTarget->pts = frameStartTime;
		m_completedTarget->end = frameStartTime + m_sampleDuration;
		m_completedTarget->due = frameStartTime + m_rtVideoDelay;
	} else {
		InvalidateCompletedBackBuffer();
		hr = m_pDXGISwapChain1->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
		if (FAILED(hr)) {
			DLog(L"CDX11VideoProcessor::Render() : GetBuffer() failed with error {}", HR2Str(hr));
			return hr;
		}
	}

	frame = edition::VideoFrame{
		.field = field, .frameStartTime = frameStartTime,
		.mfgEnabledForRate = mfgEnabledForRate, .detached = detached,
		.completedVideoOnly = completedVideoOnly, .second = second,
		.wantsProjection = wantsProjection, .projected = projected,
		.sourceReady = sourceReady,
		.frameSource = frameSource, .outputPicture = outputPicture, .processingRect = processingRect
	};
	return {};
}

// Called under the same renderer lock as Render(). A result means that the
// frame was queued, completed, or failed; no result continues native composition.
std::optional<HRESULT> CDX11VideoProcessor::RenderEditionVideo(CComPtr<ID3D11Texture2D>& pBackBuffer,
	const edition::VideoFrame& frame, HRESULT& hr)
{
    const auto ticket = m_pFilter->m_playbackCancel.Capture();
    if (ticket->Cancelled()) return S_OK;
    PollLiveStatistics();
    if (frame.field) {
        PollControlCenter();
        PollLiveColor();
    }
    m_adaptiveTone.sourceToneBeforeUpscale=false; // FA-03B: each original has its own decision
    PrepareOptionalColorBytecode(); // FA-02: CPU-only, independent of GPU warmup admission
	const auto& [field, frameStartTime, mfgEnabledForRate, detached, completedVideoOnly,
		second, wantsProjection, projected, sourceReady,
		frameSource, outputPicture, processingRect] = frame;
	const bool playFirst = !m_pFilter->WaitForExtendedStartup();
	const bool wantSr = sourceReady && CanDlssSRUpscale(frameSource, processingRect, projected);
	if (field && sourceReady && frameStartTime != INVALID_TIME) AdvanceLiveDepth(wantSr);
    if (field) PublishControlStatus(projected, wantSr, frameSource.Size() != processingRect.Size());
	if (projected && field && frameStartTime >= 0) {
		if (MfgFrameAnalysisEligible()) {
			m_mfgDecodedDifference.Submit(m_pDevice, m_pDeviceContext, m_jvrFrame.pTexture, 0, frameSource, frameStartTime);
		}
		if ((UsesDepthSr() && wantSr) || UsesDepthMfg()) {
			m_depth.Update(m_pDevice, m_pDeviceContext, m_jvrFrame.pShaderResource,
				frameSource, frameSource.Size(), frameStartTime);
		}
	}
	if (ticket->Cancelled()) return S_OK;
	const bool warmDepth = (UsesDepthMfg() && MfgDepthSourceEligible()) ||
		(UsesDepthSr() && wantSr);
	if (field && frameStartTime != INVALID_TIME && warmDepth && (playFirst || mfgEnabledForRate)) {
		m_depth.Prepare(m_pDevice);
	}
	if (ticket->Cancelled()) return S_OK;
	const bool canEnhance = !playFirst || (m_startupHasPicture && (!warmDepth || !m_depth.Loading()));
	const bool pausedMfg = sourceReady && mfgEnabledForRate && field && frameStartTime != INVALID_TIME &&
		m_pFilter->m_filterState == State_Paused && !m_pPSHalfOUtoInterlace &&
		!m_mfg.Failed();
	const bool prerollMfg = pausedMfg && !playFirst;
	// The Wait preroll may spend seconds in synchronous NGX. Start the
	// model worker first, but keep image analysis on real original PTS.
	if (!playFirst && field && sourceReady && !m_startupHasPicture &&
		m_pFilter->m_filterState == State_Paused && !m_svdLutRawTest.attempted &&
		m_pFilter->m_videoEnhancement.load() && SourceToneEligible() &&
		VideoEnhancementMayStart(false) && !ticket->Cancelled())
		StartSvdLutRawTest();
	const bool canQueueMfg = sourceReady && mfgEnabledForRate && field && frameStartTime != INVALID_TIME &&
		m_pFilter->m_filterState == State_Running && !m_pFilter->m_bClockStalled && !m_pPSHalfOUtoInterlace;
	const bool prepareMfg = canQueueMfg || pausedMfg;
	auto mfgReady = [&](ID3D11Texture2D* input) {
		// If Wait preroll was shorter than the worker, collect its result
		// without launching a second session or joining under RendererLock.
        if (!playFirst && !m_liveMfgPreparation && (prerollMfg || !m_mfg.HasWarmupJob())) return true;
        if (ticket->Cancelled()) return false;
        const bool ready = m_mfg.PollWarmup(m_pDevice, m_pDeviceContext, input);
        if (ready) m_liveMfgPreparation = false;
        return ready;
	};
	const auto overlapWaitSr = [&](ID3D11Texture2D* input) {
		// Prepare only private MFG resources while the first synchronous SR
		// request runs. The existing Warmup call still owns context binding.
		if (prerollMfg && wantSr && input && !m_startupHasPicture &&
			!m_mfg.InputSize().cx && !m_mfg.HasWarmupJob() && !m_dlssSR.Active() &&
			!m_fastShutdown && !ticket->Cancelled()) {
			m_mfg.SetCancellation(ticket);
			m_mfg.PollWarmup(m_pDevice, m_pDeviceContext, input);
		}
	};
	bool useMfg = canQueueMfg && canEnhance;
    if (useMfg && m_completingSample && !wantsProjection && !projected &&
        SkipCompletedRepeat(frameStartTime)) return S_OK;
	bool nativeWarmupSelected = false;
	bool nativeWarmupPending = false;
	m_extendedStartupPending = playFirst && (!canEnhance && (prepareMfg || wantSr));
	// Fast path is deliberately conservative.  D3D11 VP (or the original color
	// conversion shader) reconstructs chroma/CSC at native video dimensions.
	// MFG then interpolates that RGB image, and the regular resizer runs once
	// for *both* real and generated pictures in CompositeMfg().  Never bypass
	// RTX VSR/HDR, user post shaders, dithering, rotation or interlacing.
	// Auto x1 still needs the same source-first path for its original frame.
	// Switching to legacy merely because no interpolation is needed would flush
	// pending real frames and invert the source timeline.
    const bool postUpscaleRequested = prepareMfg && m_iVPSuperRes != SUPERRES_Disable && MfgPostUpscaleRequested();
    const bool postVsrCandidate = postUpscaleRequested && m_bVPUseSuperRes;
    const bool postDlssSRCandidate = postUpscaleRequested && CanDlssSRUpscale(frameSource, processingRect, projected);
    // Native-size DLAA can be evaluated after MFG without an enlargement.
    const bool postNativeDlaa = postDlssSRCandidate &&
        processingRect.Size() == frameSource.Size();
    // Extend only post-SR to the portrait equivalent of 2560x1440.
    // MfgPostUpscaleRequested still honors the explicit height cap.
    const bool portraitSr = postDlssSRCandidate && frameSource.Width() <= 1440 &&
        frameSource.Height() <= 2560 && frameSource.Height() > frameSource.Width();
    const auto primeSr = [&](const CRect& destination) {
		if (!playFirst || !canQueueMfg || !canEnhance || ticket->Cancelled()) return;
		if (m_srPrimeAttempted) {
			// A separate original after first Present, while the display still
			// runs at source cadence. Never wait for a slot or postpone MFG.
			if (!postUpscaleRequested && m_startupPresented && !m_fastShutdown && !m_resizePending &&
				m_mfg.HasWarmupJob() && !m_completedPresentFairness.Active() && !m_completedFrames.empty() && m_completedFence &&
				!m_pFilter->m_Stepping && m_pFilter->m_completedSegmentRate == 1.0) {
				const auto& head = m_completedFrames.front();
				const auto done = m_completedFence->GetCompletedValue();
				const auto lead = REFERENCE_TIME((std::max)(1.5, m_completedDisplayPacing.LeadMs()) * 10'000);
				CRefTime stream;
				if (done != UINT64_MAX && head.fence <= done && done <= m_completedFenceValue &&
					m_completedFenceValue - done <= 4 && SUCCEEDED(m_pFilter->StreamTime(stream)) &&
					head.due - REFERENCE_TIME(stream) > lead + 270'000 && !ticket->Cancelled())
					m_dlssSR.PrimePendingFlow(m_pDevice, frameSource.Width(), frameSource.Height(),
						destination.Width(), destination.Height());
			}
			return;
		}
		if (!CanPrimeSr(frameStartTime)) return;
        m_srPrimeAttempted = true;
        m_dlssSR.Prewarm(m_pDevice, frameSource.Width(), frameSource.Height(),
            destination.Width(), destination.Height());
        if (ticket->Cancelled()) m_dlssSR.CancelPrewarm();
    };
	const bool nativeMfg = prepareMfg && (!m_resizePending || detached) && !m_mfg.Failed() &&
		!m_mfgPresentFailed.load(std::memory_order_relaxed) && (completedVideoOnly || projected || !m_renderRect.IsRectEmpty()) &&
		!frameSource.IsRectEmpty() && (frameSource.Height() <= 1440 || portraitSr || postNativeDlaa) &&
		((processingRect.Width() > frameSource.Width() && processingRect.Height() > frameSource.Height()) || postNativeDlaa) &&
		((!m_bInterlaced && !m_bDoubleFrames && m_SampleFormat == D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE) || postDlssSRCandidate) &&
		m_iRotation == 0 && !m_bFlip &&
		!SourceIsHDR() && !m_bVPRTXVideoHDR && !m_bVPUseRTXVideoHDR &&
        ((m_iVPSuperRes == SUPERRES_Disable && !m_bVPUseSuperRes) || postVsrCandidate || postDlssSRCandidate) &&
		GetPostScaleSteps() == 0 &&
		m_SwapChainFmt == DXGI_FORMAT_B8G8R8A8_UNORM &&
		(projected || (m_D3D11VP.IsReady() ? m_D3D11OutputFmt : m_InternalTexFmt) == DXGI_FORMAT_B8G8R8A8_UNORM);
    if (vrstartup::Pending(vrstartup::RouteMfg) && canQueueMfg && !m_resizePending && m_startupPresented) {
        vrstartup::Mark(vrstartup::RouteMfg);
        if (wantSr) vrstartup::Mark(vrstartup::RouteWantSr);
        if (postDlssSRCandidate) vrstartup::Mark(vrstartup::RoutePostSr);
        if (nativeMfg) vrstartup::Mark(vrstartup::RouteNative);
        if (frameSource.Height() > 1440) vrstartup::Mark(vrstartup::RouteLarge);
        if (processingRect.Size() == frameSource.Size()) vrstartup::Mark(vrstartup::RouteEqual);
        if (m_SwapChainFmt != DXGI_FORMAT_B8G8R8A8_UNORM ||
            (!projected && (m_D3D11VP.IsReady() ? m_D3D11OutputFmt : m_InternalTexFmt) != DXGI_FORMAT_B8G8R8A8_UNORM))
            vrstartup::Mark(vrstartup::RouteFormat);
        if (GetPostScaleSteps() != 0) vrstartup::Mark(vrstartup::RoutePostSteps);
    }
	if (nativeMfg) {
		// No global preference changes: MPC-VR's normal VP/VSR settings remain
		// authoritative.  Set MPCVR_MFG_NATIVE_INPUT=0 to A/B the legacy path.
		static const bool nativeEnabled = [] {
			wchar_t setting[8]{};
			return GetEnvironmentVariableW(L"MPCVR_MFG_NATIVE_INPUT", setting, _countof(setting)) == 0 || setting[0] != L'0';
		}();
        // Post-MFG VSR is opt-in. A failed initialization MUST keep the
        // original VSR-before-MFG path, not silently use Shader scaling.
        auto& nativeInput = projected ? m_jvrFrame : m_mfgNativeInput;
        nativeWarmupSelected = nativeEnabled && (!postVsrCandidate || EnsureMfgPostVsr()) &&
            (projected || SUCCEEDED(nativeInput.CheckCreate(m_pDevice, DXGI_FORMAT_B8G8R8A8_UNORM,
                frameSource.Width(), frameSource.Height(), Tex2D_DefaultShaderRTarget)));
        if (nativeWarmupSelected) {
            nativeWarmupPending = !mfgReady(nativeInput.pTexture);
            if (ticket->Cancelled()) return S_OK;
            m_extendedStartupPending |= nativeWarmupPending;
            if (nativeWarmupPending && postDlssSRCandidate) primeSr(processingRect);
            if (ticket->Cancelled()) return S_OK;
            if (postDlssSRCandidate && prerollMfg) {
                overlapWaitSr(nativeInput.pTexture);
                if (ticket->Cancelled()) return S_OK;
                const CRect nativeRect(0, 0, frameSource.Width(), frameSource.Height());
                PrepareDlssSR(nativeRect, processingRect, true);
            }
        }
        if (ticket->Cancelled()) return S_OK;
        if (nativeWarmupSelected &&
            !nativeWarmupPending && (prerollMfg || (useMfg && !m_mfg.Failed()))) {
            const CRect nativeRect(0, 0, frameSource.Width(), frameSource.Height());
            HRESULT nativeHr=E_FAIL;
            if (projected) {
                nativeHr = S_OK;
            } else if (postVsrCandidate) {
                // Copy/CSC through a separate VP that has no RTX VSR enabled.
                // The regular decoder VP is never reconfigured.
                const auto held=m_D3D11VP.HoldFrame();
                if(held.pTexture) nativeHr=m_mfgPreVsrVP.ProcessExternal(
                    held.pTexture,held.ArraySlice,m_mfgNativeInput.pTexture,m_srcRect,nativeRect);
                if(FAILED(nativeHr)) {
                    m_mfgPostVsrBroken=true;
                    DLog(L"Hybrid MFG pre-VSR source conversion failed: {}; keeping Golden",HR2Str(nativeHr));
                }
            } else {
                nativeHr = m_D3D11VP.IsReady()
                    ? D3D11VPPass(m_mfgNativeInput.pTexture,m_srcRect,nativeRect,m_FieldDrawn==2)
                    : Process(m_mfgNativeInput.pTexture,m_srcRect,nativeRect,m_FieldDrawn==2);
            }
            if (SUCCEEDED(nativeHr)) {
                if (prerollMfg) {
                    // Create the NGX feature/flow/banks while the DirectShow
                    // clock is still stopped. Never enqueue a preroll frame.
                    if (!ticket->Cancelled()) {
                        m_mfg.SetCancellation(ticket);
                        m_mfg.Warmup(m_pDevice, m_pDeviceContext, nativeInput.pTexture, 2);
                    }
                }
                bool nativeOverlayHandled = false;
                if (useMfg && QueueMfg(nativeInput.pTexture, frameStartTime, nativeOverlayHandled, true, postVsrCandidate, false, projected)) {
                    m_bVPScalingUseShaders=m_D3D11VP.IsReady() && !postVsrCandidate;
                    return S_OK;
                }
            } else {
                nativeWarmupSelected = false;
            }
        }
	}

	bool videoOnly = false;
	bool overlayInputHandled = false;
	// Redraws keep the current PTS. The projected preview uses the newly
	// sampled surface directly instead of SR's cached result for that PTS.
	const auto timestamp = frameStartTime == INVALID_TIME
		? m_rtStart + (second ? m_sampleDuration / 2 : 0)
		: frameStartTime;
	auto processPicture = [&](ID3D11Texture2D* target, const CRect& rect, CTex2DRing* postScale) {
		if (ticket->Cancelled()) return S_FALSE;
        m_adaptiveTone.sourceToneBeforeUpscale=false; // retry must not inherit a prior draw decision
		const bool canWarm = !nativeWarmupSelected && prepareMfg && (!m_resizePending || postScale);
		const bool ready = !nativeWarmupPending && (!canWarm || mfgReady(target));
        if (canWarm && !ready && wantSr && CanDlssSRUpscale(frameSource, rect, projected))
            primeSr(rect);
		if (ticket->Cancelled()) return S_FALSE;
		m_extendedStartupPending |= playFirst && !ready;
		useMfg = !nativeWarmupSelected && canQueueMfg && canEnhance && ready;
		const bool srAfterNativeMfg = nativeWarmupSelected && postDlssSRCandidate &&
			(prerollMfg || (playFirst && !m_mfg.Failed()));
		const bool allowSr = sourceReady && canEnhance && ready && !srAfterNativeMfg && (field || !projected);
		if (prerollMfg && allowSr && canWarm) overlapWaitSr(target);
		if (ticket->Cancelled()) return S_FALSE;
		const auto result = Process(target, frameSource, rect, second, allowSr, timestamp, postScale,
			&overlayInputHandled, projected ? &m_jvrFrame : nullptr);
        if (playFirst && ready && canEnhance && !m_extendedStartupPending &&
            m_dlssSR.Preparing() && !ticket->Cancelled())
            PrimeSvdLutForSr();
		m_extendedStartupPending |= playFirst && m_dlssSR.Preparing();
		return result;
	};
	if (completedVideoOnly || projected || !m_renderRect.IsRectEmpty()) {
		if (completedVideoOnly) {
			hr = processPicture(pBackBuffer, outputPicture, &m_processingPostScale);
			if (FAILED(hr)) return hr;
		} else if (detached && SUCCEEDED(m_processingTexture.CheckCreate(m_pDevice, m_SwapChainFmt,
			processingRect.Width(), processingRect.Height(), Tex2D_DefaultShaderRTarget))) {
			const auto steps = GetPostScaleSteps();
			if (SUCCEEDED(m_processingPostScale.CheckCreate(m_pDevice, m_InternalTexFmt,
				processingRect.Width(), processingRect.Height(), steps))) {
				hr = processPicture(m_processingTexture.pTexture, processingRect, &m_processingPostScale);
				videoOnly = SUCCEEDED(hr);
			}
		}
		if (!completedVideoOnly && !videoOnly) {
			hr = processPicture(pBackBuffer, outputPicture, nullptr);
			if (FAILED(hr)) return hr;
		}
	}

	if (ticket->Cancelled()) return S_OK;
	// Legacy pre-MFG path: preroll the same full/display-sized input that
	// the running producer will use, without starting its presentation thread.
	const bool videoOnlyInput = videoOnly || completedVideoOnly;
	if (prerollMfg && (!m_resizePending || videoOnlyInput) &&
	    !m_mfg.InputSize().cx) {
		auto* mfgInput = videoOnly ? m_processingTexture.pTexture.p : pBackBuffer.p;
        if (mfgInput) {
            if (!ticket->Cancelled()) {
                m_mfg.SetCancellation(ticket);
                m_mfg.Warmup(m_pDevice, m_pDeviceContext, mfgInput, 2);
            }
        }
	}
	// Legacy path preserves VSR/HDR and all other native renderer features.
	// A back-buffer-sized input may need to fall back while its resize is pending.
	auto* pictureTexture = videoOnly ? m_processingTexture.pTexture.p : pBackBuffer.p;
	if (useMfg && (!m_resizePending || videoOnlyInput)) {
		if (QueueMfg(pictureTexture, frameStartTime, overlayInputHandled, false, false, videoOnlyInput, projected)) return S_OK;
	} else if (sourceReady && mfgEnabledForRate && !m_resizePending && m_pFilter->m_filterState == State_Running) {
        const bool canHandoff=field && frameStartTime>=0 && !m_completingSample &&
            !m_pFilter->m_bClockStalled && !m_pPSHalfOUtoInterlace;
        if (!canHandoff || (!m_mfgLegacyFallbackActive && !(m_mfg.Failed() && RetireLegacyMfgForFallback())))
            StopMfg(false);
    }
	if (!m_completedTarget && (videoOnly || projected || !m_renderRect.IsRectEmpty())) {
        const auto atPicture=videoOnly ? processingRect : outputPicture;
        BeginAdaptiveToneLegacy(pictureTexture,atPicture,timestamp);
        DrawSvdLut(pictureTexture, atPicture, timestamp);
        DrawAdaptiveToneTarget(pictureTexture,atPicture,timestamp);
        m_adaptiveTone.allowDraw=false;
	}
	if (projected && DepthOverlayEnabled() && !overlayInputHandled) {
		DrawDepthOverlay(pictureTexture, videoOnlyInput ? processingRect : outputPicture, timestamp);
	} else if (!wantsProjection && !overlayInputHandled && (videoOnly || m_renderRect == m_videoRect)) {
		BlendSourceDepthOverlay(pictureTexture, videoOnly ? m_processingTexture.pShaderResource.p : nullptr,
			videoOnly ? processingRect : outputPicture, timestamp);
	}
	if (videoOnly) {
		hr = ResizeShaderPass(m_processingTexture, pBackBuffer, processingRect, outputPicture, 0);
	}
    // Do this only after the direct fallback's final colour/resize work,
    // before native subtitles/OSD/Present. The completed path below owns
    // its target independently and never enters the legacy bridge.
    if (!m_completingSample && field && frameStartTime>=0 &&
        m_pFilter->m_filterState==State_Running && !m_pFilter->m_bClockStalled && !m_pPSHalfOUtoInterlace &&
        m_mfgLegacyFallbackActive) {
        if (FAILED(hr)) return hr;
        if (const auto queued=QueueLegacyMfgFallback(pBackBuffer,frameStartTime,projected)) return *queued;
    }
	if (m_completingSample && m_completedTarget) {
		if (FAILED(hr)) return hr;
        // MFG bypass/disabled/failure: finalize the same original before it
        // becomes immutable in the completed queue. No extra copy if inactive.
        if (m_adaptiveTone.sourceToneBeforeUpscale) {
            m_completedTarget->sourceColorFinal=true;
        } else if (SourceToneEligible()) {
            auto& target=*m_completedTarget;
            auto* corrected=PrepareSourceTone(target.image,target.picture,timestamp);
            if (corrected && corrected != target.image.pTexture.p) {
                // PrepareSourceTone has unbound the completed draw. All
                // scratch reads/writes are ordered on the same immediate
                // context; NGX uses its own copied/shared bank inputs.
                // Only the unpublished target exchanges ownership here.
                // Render returns after queuing, so pBackBuffer's local
                // reference to the old target is not used for another draw.
                if (!TryAdoptCompletedColorOutput(target.image, m_adaptiveTone.sourceOutput,
                        corrected, pBackBuffer.p, target.picture, target.videoOnly,
                        target.fence, target.backBufferReadFence)) {
                    m_pDeviceContext->CopyResource(target.image.pTexture, corrected);
                }
            }
            target.sourceColorFinal=true;
        }
		if (!m_completedBatches.empty()) {
			m_completedBatches.push_back({std::move(*m_completedTarget), {}});
			m_completedPresenter.Wake();
			m_startupHasPicture = true;
			return S_OK;
		}
		if (!QueueCompletedFrame(std::move(*m_completedTarget))) return E_FAIL;
		m_pDeviceContext->Flush();
		m_startupHasPicture = true;
		return S_OK;
	}
	return {};
}
