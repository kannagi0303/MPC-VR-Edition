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
#include "VideoRenderer.h"
#include "Depth/Depth.h"
#include "Depth/DecodedFrameLookahead.h"
#include "Depth/DepthLookahead.h"
#include "Mfg/AvcPresentationClock.h"

HRESULT CMpcVideoRenderer::CompleteConnect(IPin* pReceivePin)
{
    vrstartup::Mark(vrstartup::Connect);
	m_switchTrace.Mark("connect.enter");
	m_strFilm.clear();
	m_localFile = false;
	m_avcSourceClock.reset();
	m_correctedSourcePts = 0;
	CComPtr<IEnumFilters> filters;
	if (m_pGraph && SUCCEEDED(m_pGraph->EnumFilters(&filters))) {
		CComPtr<IBaseFilter> filter;
		while (filters->Next(1, &filter, nullptr) == S_OK) {
			CComQIPtr<IFileSourceFilter> source(filter);
			LPOLESTR path = nullptr;
			if (source && SUCCEEDED(source->GetCurFile(&path, nullptr)) && path) {
				const std::wstring name(path);
				CoTaskMemFree(path);
				m_strFilm = name.substr(name.find_last_of(L"\\/") + 1);
				const auto attributes = GetFileAttributesW(name.c_str());
				m_localFile = name.size() >= 3 && name[1] == L':' && GetDriveTypeW(name.substr(0, 3).c_str()) == DRIVE_FIXED &&
					attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
				if (m_localFile) {
					try {
						auto timing = std::make_unique<mfg::AvcPresentationClock>();
						timing->Load(name.c_str());
						if (timing->Available()) m_avcSourceClock = std::move(timing);
					} catch (const std::bad_alloc&) {
						DLog(L"AVC presentation timing inspection unavailable");
					}
				}
				break;
			}
			filter.Release();
		}
	}
	if (m_localFile && !m_depthLookahead) {
        const auto depthMs = depthsettings::LookaheadMs();
        // Preserve the old opt-in depth path. Default color staging uses
        // the Completed producer, and does not bypass AVC time correction.
        if (depthMs || !m_avcSourceClock) {
            try {
                m_depthLookahead = std::make_unique<DecodedFrameLookahead>(*this, depthMs, !depthMs);
            } catch (...) {
                DLog(L"original lookahead worker unavailable; retaining synchronous delivery");
            }
        }
    }
	const HRESULT hr = __super::CompleteConnect(pReceivePin);
	m_switchTrace.Mark("connect.base.done", hr);
	if (SUCCEEDED(hr)) {
		m_switchTrace.Connected();
		auto profile = jvr::FindMediaProfile(g_hInst, m_strFilm);
		CAutoLock render(&m_RendererLock);
		m_jvrMediaProfile = std::move(profile);
		m_connectedWait = m_Sets.bWaitForExtendedStartup;
		if (m_VideoProcessor->Type() == VP_DX11) {
            vrstartup::Mark(WaitForExtendedStartup() ? vrstartup::WaitExtended : vrstartup::PlayFirst);
            vrstartup::Mark(m_Sets.iMfgProcessingMode == 1 ? vrstartup::GenerateFirst : vrstartup::UpscaleFirst);
			const bool mfg = m_Sets.iMfgMultiplier >= 2;
			const bool depth = (m_Sets.bDlssSR && m_Sets.bUseZipDepthSr) ||
				(mfg && m_Sets.bUseZipDepthMfg && !m_Sets.FlowOnly());
			CDepth::PrimeStartupShaders(depth, mfg || m_Sets.bDlssSR);
		}
		if (auto* dx11 = dynamic_cast<CDX11VideoProcessor*>(m_VideoProcessor.get());
			dx11 && dx11->m_jvrFlatView != JvrProjectionRequested(m_Sets)) {
			dx11->Configure(m_Sets);
		}
	}
	m_switchTrace.Mark("connect.done", hr);
	return hr;
}

HRESULT CMpcVideoRenderer::BreakConnect()
{
	m_switchTrace.Mark("disconnect.enter");
    // DirectShow normally stops before disconnecting. Do not wait under
    // graph locks, and do not retire a live timeline on a failed disconnect.
    if (!OriginalDeliveryIdle() && !m_playbackCancel.Capture()->Cancelled()) {
        m_switchTrace.Mark("disconnect.busy");
        return VFW_E_WRONG_STATE;
    }
	const HRESULT hr = __super::BreakConnect();
	m_switchTrace.Mark("disconnect.base.done", hr);
	if (SUCCEEDED(hr)) {
        if (m_depthLookahead && m_depthLookahead->OriginalColor()) CancelEditionDelivery();
		CAutoLock render(&m_RendererLock);
		m_jvrMediaProfile.reset();
		m_connectedWait.reset();
	}
	m_switchTrace.Mark("disconnect.done", hr);
	return hr;
}

bool CMpcVideoRenderer::JvrProjectionRequested(const Settings_t& settings) const
{
	return settings.bUseD3D11 && settings.bJvrFlatView && m_jvrMediaProfile &&
		m_jvrMediaProfile->type == jvr::ProjectionType::JvrSbs;
}

