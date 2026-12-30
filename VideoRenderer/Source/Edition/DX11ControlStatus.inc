// SPDX-License-Identifier: GPL-3.0-or-later
// Included after LiveColorReader. Sample existing evidence on original frames.
// This path must not wait for GPU completion, query workers or load settings.
__declspec(noinline) void CDX11VideoProcessor::PublishControlStatus(bool projected, bool wantSr, bool resizing)
{
    namespace cc = edition::control;
    using namespace EditionStatus;
    auto& vr = *m_pFilter;
    if (!vr.m_liveColor || !vr.m_liveColor->status.due()) return;
    auto& live = *vr.m_liveColor;
    const auto now = GetTickCount64();
    const auto recent = [now](uint64_t tick) { return tick && now - tick <= 1000; };
    const auto drawn = m_statusDraws;
    m_statusDraws = {};
    Report r{};
    const auto desired = live.routing.effective(vr.m_Sets);
    const bool sdr = !SourceIsHDR() && !m_bVPUseRTXVideoHDR && !m_pPSHalfOUtoInterlace &&
        m_currentSwapChainColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    const auto color = [sdr](int level, bool used, bool failed) {
        return !level ? Off : !sdr ? Inapplicable : used ? Active : failed ? Failed : Preparing;
    };
    const auto tone = color(vr.m_adaptiveTone.load(), drawn.tone, m_adaptiveTone.shaderFailed);
    const auto memory = color(vr.m_memoryColor.load(), drawn.memory, m_perceptual.failedStandalone);
    const auto skin = color(vr.m_skinTone.load(), drawn.skin, m_perceptual.failedStandalone);
    const auto lut = color(vr.m_videoEnhancement.load(), drawn.lut, m_svdLutRawTest.failed ||
        m_svdLutRawTest.model.GetState() == svdlut::ModelWorker::State::Failed);
    r.set(cc::Tone, tone);
    r.set(cc::Memory, memory);
    r.set(cc::Skin, skin);
    r.set(cc::Color, lut);
    State master = Off;
    for (const auto state : {tone, memory, skin, lut}) {
        if (state == Active) { master = Active; break; }
        if (state != Off && master != Failed) master = state;
    }
    r.set(cc::Master, master);

    const auto count = m_mfgGeneratedPresents.load(std::memory_order_relaxed);
    if (!m_mfgMultiplier || !m_mfgInputModeKnown || live.routing.pending || live.generation.pending)
        live.lastGenerated = 0;
    else if (count > live.generated) live.lastGenerated = now;
    live.generated = count;
    const auto fg = live.generation.pending || live.routing.pending ? Preparing : !m_mfgMultiplier ? Off :
        MfgSourceMeetsDisplayRate() || m_VendorId != PCIV_NVIDIA ? Inapplicable :
        m_mfg.Failed() || m_mfgPresentFailed ? Failed : recent(live.lastGenerated) ? Active :
        m_mfgInputModeKnown && !m_mfg.HasWarmupJob() && m_mfgEffectiveMultiplier.load() == 1 ? Idle : Preparing;
    r.set(cc::Auto, fg);
    r.set(cc::Flow, fg);
    r.set(cc::Preset, m_mfg.FlowOnly() ? Inapplicable : fg);
    const bool startup = live.startupPreview < 0 ? desired.bWaitForExtendedStartup : live.startupPreview != 0;
    r.set(cc::Startup, startup == vr.WaitForExtendedStartup() ? Active : EditionStatus::Deferred);

    const auto sr = !desired.bDlssSR ? Off : !wantSr ? Inapplicable :
        m_dlssSRInputStatus ? Failed : m_dlssSR.Active() ? Active : Preparing;
    const auto vsr = !desired.iVPSuperRes ? Off : desired.bDlssSR || !m_bVPUseSuperRes ||
        !resizing || projected ? Inapplicable : recent(m_editionVsr.tick) ? Active : Idle;
    r.set(cc::Sr, sr);
    r.set(cc::Vsr, vsr);
    r.set(cc::Scaling, !m_bVPScaling ? Off : !resizing || !m_D3D11VP.IsReady() ||
        m_bVPScalingUseShaders ? Inapplicable : Active);
    const bool after = sr == Active ? m_mfgLastNativeInput : m_editionVsr.afterMfg;
    r.set(cc::Order, fg != Active ? fg : sr == Preparing ? Preparing :
        (sr == Active || vsr == Active) && after == UpscaleAt(UpscaleSlot::AfterMfg) ? Active : Inapplicable);

    const auto projection = !desired.bJvrFlatView ? Off : projected ? Active :
        m_jvrShaderFailed ? Failed : !CanProjectJvr() ? Inapplicable : Preparing;
    for (auto field : {cc::Projection, cc::Eye, cc::Vertical, cc::Reprojection}) r.set(field, projection);
    const auto& depth = m_depth.GetCounters();
    const bool depthSr = UsesDepthSr() && wantSr;
    const bool depthFg = UsesDepthMfg() && !m_mfg.FlowOnly() && m_mfgMultiplier &&
        !MfgSourceMeetsDisplayRate() && MfgDepthSourceEligible();
    const auto depthState = live.pendingDepth ? Preparing : !UsesDepthSr() && !UsesDepthMfg() ? Off :
        !depthSr && !depthFg ? Inapplicable : m_depth.Unavailable() ? Failed :
        (depthSr && recent(depth.lastSrUseTick)) || (depthFg && recent(depth.lastMfgUseTick)) ? Active : Preparing;
    r.set(cc::Depth, depthState);
    r.set(cc::Overlay, !m_showDepthOverlay ? Off : m_depthOverlayShaderFailed ? Failed :
        drawn.overlay ? Active : depthState == Active ? Idle : depthState == Off ? Inapplicable : depthState);
    r.set(cc::Motion, !m_showMfgMotion ? Off : drawn.motion ? Active :
        fg == Active ? Idle : fg == Off ? Inapplicable : fg);
    r.set(cc::Stats, m_bShowStats ? Active : Off);
    r.set(cc::Badges, !m_showFeatureStatus.load() ? Off : m_bShowStats ? Active : Inapplicable);
    r.set(cc::Details, !m_showEditionDetails ? Off : m_bShowStats && m_showFeatureStatus.load() ? Active : Inapplicable);
    r.set(cc::Corner, !m_badgePosition.load() ? Off : m_badgeMark.failed ? Failed : drawn.badges ? Active : Idle);
    r.set(cc::Logo, !m_showStartupLogo.load() ? Off : m_startupMark.failed ? Failed : drawn.logo ? Active : Idle);
    live.status.publish(r);
}
