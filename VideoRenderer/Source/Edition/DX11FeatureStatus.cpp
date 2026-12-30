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
#include "Helper.h"
#include "DX11VideoProcessor.h"
#include "VideoRenderer.h"
#include "Mfg/DisplayCadence.h"

#include "Mfg/Runtime.h"

// Predict from source and configured processing geometry before the lazy
// services become active. Actual performance remains in Statistics.
void CDX11VideoProcessor::PlanPlaybackBadges()
{
    using namespace edition::osd;
    std::array<Badge,7> plan{};
    const bool projected = CanProjectJvr();
    const auto src = projected ? ProcessingSourceRect(true) : m_srcRect;
    const auto dst = ProcessingRect();
    const bool dlss = CanDlssSRUpscale(src, dst, projected);
    const bool vsr = !projected && m_bVPUseSuperRes && m_VendorId == PCIV_NVIDIA &&
        m_iVPSuperRes != SUPERRES_Disable && m_iVPSuperRes != SUPERRES_DLSS_SR &&
        dst.Width() > src.Width() && dst.Height() > src.Height();
    if (dlss || vsr) {
        plan[0] = ScaleBadge({int(src.Width()),int(src.Height())},
                             {int(dst.Width()),int(dst.Height())},dlss);
    }

    const auto requested = m_mfgMultiplier.load(std::memory_order_relaxed);
    if (requested >= 2 && m_VendorId == PCIV_NVIDIA && m_rtAvgTimePerFrame > 0 &&
        m_dRefreshPeriodMs > 0 && !m_pPSHalfOUtoInterlace && !MfgSourceMeetsDisplayRate()) {
        const double fps = double(UNITS)/m_rtAvgTimePerFrame;
        const double refresh = 1000.0/m_dRefreshPeriodMs;
        // An uninitialized NGX runtime can report zero generated slots.
        const unsigned reported = m_mfg.MaxAvailableMultiplier();
        const unsigned cap = reported >= 2 ? reported : mfg::MaxMultiplier;
        const auto multiplier = requested == mfg::AutoMultiplier ? cap :
            (std::min)(cap,mfg::DisplayBudgetMultiplier(requested,fps,refresh));
        const int goal = CadenceTarget(fps,refresh,multiplier);
        if (goal) plan[1] = {m_mfg.FlowOnly() ? Kind::Flow : Kind::Mfg, {}, {}, goal, RoundedFps(fps)};
    }

    if (!SourceIsHDR() && !m_bVPUseRTXVideoHDR && !m_pPSHalfOUtoInterlace &&
        m_currentSwapChainColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) {
        if (m_pFilter->m_adaptiveTone.load()) plan[2].kind = Kind::Tone;
        if (m_pFilter->m_memoryColor.load()) plan[3].kind = Kind::Memory;
        if (m_pFilter->m_videoEnhancement.load()) plan[4].kind = Kind::Color;
        if (m_pFilter->m_skinTone.load()) plan[5].kind = Kind::Skin;
    }
    if (projected) plan[6].kind = Kind::Flat;
    m_badgeSequence.Plan(plan);
}

LONG CDX11VideoProcessor::DrawFeatureStatus(ID3D11Texture2D* target)
{
    const int state = m_pFilter->m_filterState;
    if (!target || !m_pDevice || (state != State_Running && state != State_Paused) ||
        m_pFilter->m_bFlushing) return 0;

    std::lock_guard guard(m_featureStatusMutex);
    const auto tick = GetTickCount64();
    const auto run = m_pFilter->m_featureOsdRun.load(std::memory_order_relaxed);
    // Start one independent display cycle. Do not restart playback or advance
    // the renderer run counter. A paused graph consumes the request on resume.
    const unsigned replay = state == State_Running ? ReadOsdReplay() : 0u;
    if (m_featureStatusOsdRun != run || replay) m_osdReplay = replay;
    const unsigned corner = m_osdReplay ? (m_osdReplay & 7u) : m_badgePosition.load(std::memory_order_relaxed);
    const auto playback = m_pFilter->m_featureStatusPlaybackRun.load(std::memory_order_relaxed);
    // Paused redraws reuse the last animation sample. Do not start on preroll.
    // Run changes on resume even if no redraw happened during the pause.
    if (m_featureStatusOsdRun != run || replay) {
        if (replay) m_startupMarkRun = ~run;
        if (state != State_Running) return 0;
        m_featureStatusOsdRun = run;
        m_markTime = tick;
        if (corner) PlanPlaybackBadges();
        else m_badgeSequence = {};
    }
    else if (state == State_Running && playback == m_markPlaybackRun) {
        m_markTime += tick - m_markTick;
    }
    if (state == State_Running) {
        m_markPlaybackRun = playback;
        m_markTick = tick;
    }
    const auto now = m_markTime;
    const LONG offset = DrawStartupMark(target, run, now);
    if (!corner) { m_badgeSequence = {}; m_badgeBackdrop = {}; }
    if (offset) return offset;
    if (!corner) { m_osdReplay = 0; return 0; }
    if (state == State_Running) m_badgeSequence.JoinAudio(m_audioBadgeReader,now);
    const auto page = m_badgeSequence.Next(now,corner);
    if (page.first.kind == edition::osd::Kind::None) {
        m_osdReplay = 0;
        if (m_badgeBackdrop.width) m_badgeBackdrop = {};
        return 0;
    }
    return DrawMark(target, now-page.start, &page);
}
