// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cwchar>
#include <windows.h>

namespace edition::cc {
constexpr bool allowed(DWORD vk) noexcept {
    return (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') ||
        (vk >= VK_F1 && vk <= VK_F11 && vk != VK_F10);
}

// Low byte = VK, then Ctrl, Shift, Alt. Zero disables launch.
inline DWORD binding() noexcept {
    DWORD value = 0, size = sizeof(value);
    const auto rc = RegGetValueW(HKEY_CURRENT_USER, L"Software\\MPC Edition\\Control Center",
        L"Shortcut", RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) return 'C';
    return rc == ERROR_SUCCESS ? value : 0;
}

struct Target {
    wchar_t path[MAX_PATH]{};
    HWND window = nullptr;
};

inline BOOL CALLBACK findWindow(HWND hwnd, LPARAM param) {
    if (!GetPropW(hwnd, L"MPCEdition.ControlCenter.v1")) return TRUE;
    auto& target = *reinterpret_cast<Target*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    wchar_t file[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool same = QueryFullProcessImageNameW(process, 0, file, &size)
        && !_wcsicmp(file, target.path);
    CloseHandle(process);
    if (same) target.window = hwnd;
    return !same;
}

inline bool companionPath(HMODULE module, Target& target) noexcept {
    const DWORD length = GetModuleFileNameW(module, target.path, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    auto* name = std::wcsrchr(target.path, L'\\');
    constexpr wchar_t exe[] = L"MPCControlCenter.exe";
    if (!name || name + 1 - target.path + _countof(exe) > MAX_PATH) return false;
    std::wmemcpy(name + 1, exe, _countof(exe));
    return true;
}

constexpr bool canLaunch(DWORD attributes) noexcept {
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

inline std::atomic_bool pending{false};
inline void CALLBACK launch(PTP_CALLBACK_INSTANCE instance, void* context) noexcept {
    // Only the module reference survives the key callback. No graph/UI pointers.
    const auto module = static_cast<HMODULE>(context);
    FreeLibraryWhenCallbackReturns(instance, module);
    struct Reset { ~Reset() { pending.store(false); } } reset;
    Target target;
    if (!companionPath(module, target)) return;
    EnumWindows(findWindow, reinterpret_cast<LPARAM>(&target));
    if (target.window) {
        if (IsIconic(target.window)) ShowWindowAsync(target.window, SW_RESTORE);
        SetForegroundWindow(target.window);
        return;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(target.path, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

inline bool handle(HWND main, HWND view, HWND renderer, WPARAM key, LPARAM flags) noexcept {
    if ((flags & 0x80000000) || !allowed(static_cast<DWORD>(key)) ||
        !main || GetForegroundWindow() != main) return false;
    const HWND focus = GetFocus();
    if (!focus || (focus != main && focus != view && focus != renderer)) return false;
    GUITHREADINFO gui{sizeof(gui)};
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &gui) || gui.hwndCaret ||
        (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_INMOVESIZE | GUI_SYSTEMMENUMODE)) ||
        GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) return false;
    const DWORD chord = static_cast<DWORD>(key) | (GetKeyState(VK_CONTROL) < 0 ? 256 : 0)
        | (GetKeyState(VK_SHIFT) < 0 ? 512 : 0) | (GetKeyState(VK_MENU) < 0 ? 1024 : 0);
    if (binding() != chord) return false;
    // A standalone renderer must leave the player's binding untouched,
    // including held keys. Probe only on the matching key, never per frame.
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(&launch), &module)) {
        Target target;
        if (!companionPath(module, target) || !canLaunch(GetFileAttributesW(target.path))) {
            FreeLibrary(module);
            return false;
        }
        if ((flags & 0x40000000) || pending.exchange(true)) {
            FreeLibrary(module);
            return true;
        }
        if (TrySubmitThreadpoolCallback(launch, module, nullptr)) return true;
        pending.store(false);
        FreeLibrary(module);
    }
    return false;
}
}
