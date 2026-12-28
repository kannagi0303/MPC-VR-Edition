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
#include "VideoRenderer.h"
#include "Edition/WindowMessages.h"
#include "Edition/StartupCard.h"
#include "Edition/StartupTiming.h"
#include <condition_variable>
#include <mutex>

namespace {
// The renderer allows one live instance. Serialize only attachment and
// callback admission, never the window procedure or a renderer lock.
std::mutex windowGate;
std::condition_variable callbacksIdle;
unsigned activeCallbacks = 0;
constexpr UINT CloseRetired = WM_APP + 0x3A4;
HWND remakeOwner = nullptr;
HWND replacement = nullptr;

struct WindowCallback {
	CMpcVideoRenderer* owner;
	explicit WindowCallback(HWND hwnd) {
		std::lock_guard lock(windowGate);
		owner = reinterpret_cast<CMpcVideoRenderer*>(GetWindowLongPtrW(hwnd, 0));
		if (owner) ++activeCallbacks;
	}
	~WindowCallback() {
		if (owner) {
			std::lock_guard lock(windowGate);
			if (!--activeCallbacks) callbacksIdle.notify_all();
		}
	}
};
}

LRESULT CALLBACK RendererWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_NCCREATE) {
		const auto owner = reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams;
		SetWindowLongPtrW(hwnd, 0, reinterpret_cast<LONG_PTR>(owner));
	}
	if (msg == CloseRetired) {
		// Never close a live replacement if Windows recycled the handle.
		if (!GetWindowLongPtrW(hwnd, 0)) DestroyWindow(hwnd);
		return 0;
	}
	{
		WindowCallback callback(hwnd);
		if (callback.owner) {
			if (const auto result = callback.owner->OnReceiveMessage(hwnd, msg, wp, lp)) return *result;
		}
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND DetachRendererWindow(HWND hwnd, CMpcVideoRenderer* owner, bool drain)
{
	std::unique_lock lock(windowGate);
	if (hwnd && (GetWindowLongPtrW(hwnd, 0) != reinterpret_cast<LONG_PTR>(owner) ||
			!SetWindowLongPtrW(hwnd, 0, 0))) hwnd = nullptr;
	// Only final destruction drains callbacks, outside RendererLock. No wait
	// for the window thread to dispatch a message when it is idle or blocked.
	if (drain) {
		owner->m_switchTrace.Mark("window.drain", activeCallbacks);
		callbacksIdle.wait(lock, [] { return !activeCallbacks; });
		owner->m_switchTrace.Mark("window.drained");
	}
	return hwnd;
}

void CloseDetachedWindow(HWND hwnd)
{
	if (!hwnd) return;
	if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId()) {
		DestroyWindow(hwnd);
		return;
	}
	if (SendMessageTimeoutW(hwnd, CloseRetired, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 100, nullptr)) return;
	// A stalled owner may resume after the player unloads the filter. Keep
	// the detached window procedure executable until process exit in this case.
	HMODULE module = nullptr;
	if (IsWindow(hwnd) && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
			reinterpret_cast<LPCWSTR>(&RendererWindowProc), &module)) {
		PostMessageW(hwnd, CloseRetired, 0, 0);
	}
}

HWND RemakeRendererWindow(HWND hwnd, bool disabled)
{
	// Init serializes replacements. Claim any completed result, even if
	// the send expired just before the owner returned from its procedure.
	{
		std::lock_guard lock(windowGate);
		remakeOwner = hwnd;
		replacement = nullptr;
	}
	SendMessageTimeoutW(hwnd, WM_VR_REMAKE, disabled, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2000, nullptr);
	std::lock_guard lock(windowGate);
	remakeOwner = nullptr;
	return replacement;
}

// bDisabled: the window being replaced was disabled, and so is this one from the
// start. MPC-HC disables whatever the renderer puts in its video area once the owner
// is set, so that the mouse falls through to its own window, which is the one that
// hides the pointer after two seconds. A replacement made enabled took the mouse for
// itself, and the pointer stayed over the film until it was closed -- upstream's fault
// too, with any setting that has the window made again, the HDR output list first among them.
HWND CMpcVideoRenderer::CreateVideoWindow(const bool bDisabled)
{
	return CreateWindowExW(
		0,
		RendererWindowClassName,
		nullptr,
		WS_VISIBLE | WS_CHILDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | (bDisabled ? WS_DISABLED : 0),
		CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
		m_hWndParent,
		nullptr,
		g_hInst,
		this
	);
}

void CMpcVideoRenderer::ApplyPendingGeometry()
{
	const HWND window = m_hWndWindow;
	if (window && !m_RendererLock.TryLock()) {
		// DXGI may be waiting for this window to process a synchronous message.
		// Coalesce geometry changes and give the message pump back to the player.
		if (!m_geometryPosted.exchange(true) && !PostMessageW(window, WM_VR_GEOMETRY, 0, 0)) {
			m_geometryPosted = false;
		}
		return;
	}
	if (!window) m_RendererLock.Lock();
	struct Unlock { CCritSec& lock; ~Unlock() { lock.Unlock(); } } render{m_RendererLock};
	std::optional<CRect> windowRect, videoRect;
	{
		std::lock_guard lock(m_pendingGeometryLock);
		windowRect.swap(m_pendingWindowRect);
		videoRect.swap(m_pendingVideoRect);
	}
	if (windowRect) ApplyWindowPosition(*windowRect);
	if (videoRect && *videoRect != m_videoRect) {
		m_videoRect = *videoRect;
		m_VideoProcessor->SetVideoRect(*videoRect);
	}
	auto* dx11 = dynamic_cast<CDX11VideoProcessor*>(m_VideoProcessor.get());
	const bool presenting = dx11 && m_filterState == State_Running &&
		(dx11->CompletedFramesPending() || dx11->m_completedLast);
	if ((windowRect || videoRect) && m_bForceRedrawing && !presenting) Redraw();
}

std::optional<LRESULT> CMpcVideoRenderer::HandleEditionWindowMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (uMsg == WM_VR_GEOMETRY) {
		if (!SetTimer(hwnd, VR_GEOMETRY_TIMER, 15, nullptr)) m_geometryPosted = false;
		return 0;
	}
	if (uMsg == WM_TIMER && wParam == VR_GEOMETRY_TIMER) {
		KillTimer(hwnd, VR_GEOMETRY_TIMER);
		m_geometryPosted = false;
		ApplyPendingGeometry();
		return 0;
	}
	if (uMsg == WM_CREATE) {
		// The label is a native child window, not a video/MFG OSD. It can
		// paint on the black area before the first GPU frame exists.
		m_hStartupOverlay = edition::osd::CreateStartupCard(hwnd, g_hInst);
		if (m_hStartupOverlay) {
			ResizeStartupOverlay(hwnd);
			if (m_bStartupOverlayPending.load(std::memory_order_acquire)) {
				SetWindowTextW(m_hStartupOverlay, m_startupFeatureText.load(std::memory_order_relaxed));
				edition::osd::ShowStartupCard(hwnd, m_hStartupOverlay);
			}
		}
		return 0;
	}
	if (uMsg == WM_SIZE && m_bStartupOverlayPending.load(std::memory_order_acquire)) {
		ResizeStartupOverlay(hwnd);
	}
	if (uMsg == WM_TIMER && wParam == edition::osd::StartupTimer) {
		if (m_hStartupOverlay && GetParent(m_hStartupOverlay) == hwnd) {
			edition::osd::TickStartupCard(hwnd, m_hStartupOverlay,
				m_bStartupOverlayPending.load(std::memory_order_acquire));
		} else {
			KillTimer(hwnd, edition::osd::StartupTimer);
		}
		return 0;
	}
	if (uMsg == WM_VR_STARTUP_OVERLAY) {
		if (m_hStartupOverlay && GetParent(m_hStartupOverlay) == hwnd) {
			// Use the current state, not a potentially stale queued command.
			const bool show = m_bStartupOverlayPending.load(std::memory_order_acquire);
			if (show) {
				ResizeStartupOverlay(hwnd);
				SetWindowTextW(m_hStartupOverlay, m_startupFeatureText.load(std::memory_order_relaxed));
			}
			if (show) edition::osd::ShowStartupCard(hwnd, m_hStartupOverlay);
			else edition::osd::FinishStartupCard(hwnd, m_hStartupOverlay, static_cast<DWORD>(lParam));
			if (show) SetWindowPos(m_hStartupOverlay, HWND_TOP, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		}
		return 0;
	}
	if (uMsg == WM_DRAWITEM && lParam && m_hStartupOverlay) {
		const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
		if (item.hwndItem == m_hStartupOverlay && item.CtlType == ODT_STATIC) {
			edition::osd::PaintStartupCard(item);
			vrstartup::CardPaint();
			return TRUE;
		}
	}
	if (uMsg == WM_DESTROY && hwnd == m_hWndWindow) {
		KillTimer(hwnd, edition::osd::StartupTimer);
		m_geometryPosted = false;
		// Windows destroys children automatically. No cross-thread wait or
		// extra DestroyWindow call is needed during player shutdown.
		m_hStartupOverlay = nullptr;
	}
	if (uMsg == WM_VR_REMAKE) {
		{
			std::lock_guard lock(windowGate);
			if (remakeOwner != hwnd) return 0;
		}
		const HWND made = CreateVideoWindow(wParam != 0);
		{
			std::lock_guard lock(windowGate);
			if (remakeOwner == hwnd) {
				replacement = made;
				return 0;
			}
		}
		// The caller timed out during creation and has already fallen back.
		if (made) DestroyWindow(made);
		return 0;
	}

	return {};
}
