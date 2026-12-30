// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../external/minhook/src/edition_timing.h"
#include "SwitchTrace.h"

namespace edition::window_hooks {
using mpcvr::exit_timing::Recorder;

template<class Pos, class Style>
inline void install(Recorder& trace, Pos move, Style setStyle, Pos& originalMove,
                    Style& originalStyle, bool& ownsMove, bool& ownsStyle)
{
    // MH_CreateHook writes the trampoline only on success. Do not overwrite
    // an existing detour's trampoline if another renderer owns the target.
    trace.Mark("hook.create.begin");
    const auto pos = MH_CreateHook(SetWindowPos, move, reinterpret_cast<LPVOID*>(&originalMove));
    trace.Mark("hook.create.pos", DWORD(pos));
    const auto attr = MH_CreateHook(SetWindowLongA, setStyle, reinterpret_cast<LPVOID*>(&originalStyle));
    ownsMove = pos == MH_OK;
    ownsStyle = attr == MH_OK;
    trace.Mark("hook.create.done", DWORD(pos), DWORD(attr));
    if (ownsMove || ownsStyle) {
        const auto status = MH_EnableHook(MH_ALL_HOOKS);
        trace.Mark("hook.enable.done", DWORD(status));
    }
}

inline void release(Recorder& trace, bool position, bool style)
{
    if (!position && !style) return;
    // DX9 uses the same targets with different detours. Never disable all
    // hooks. Only DX11 teardown uses the queued API in this static library.
    const bool measure = trace.Mark("hook.queue.begin", position, style) != 0;
    const auto pos = position ? MH_QueueDisableHook(SetWindowPos) : MH_ERROR_NOT_CREATED;
    const auto attr = style ? MH_QueueDisableHook(SetWindowLongA) : MH_ERROR_NOT_CREATED;
    trace.Mark("hook.queue.done", DWORD(pos), DWORD(attr));
    if (pos == MH_OK || attr == MH_OK) {
        EditionHookTiming t{};
        const auto result = EditionApplyQueued(measure ? &t : nullptr);
        trace.Mark("hook.batch.done", DWORD(result), t.threads);
        if (measure) {
            LARGE_INTEGER freq{};
            QueryPerformanceFrequency(&freq);
            const auto us = [&](LARGE_INTEGER a, LARGE_INTEGER b) -> DWORD {
                if (!a.QuadPart || b.QuadPart < a.QuadPart || !freq.QuadPart) return 0;
                return DWORD((b.QuadPart - a.QuadPart) * 1000000 / freq.QuadPart);
            };
            trace.Mark("hook.lock.scan.us", us(t.start, t.locked), us(t.locked, t.freezing));
            trace.Mark("hook.freeze.resume.us", us(t.freezing, t.frozen), us(t.patched, t.resumed));
            trace.Mark("hook.restore.us", us(t.frozen, t.patched));
        }
    }
    // Already disabled hooks need no further Freeze. If queueing or applying
    // failed, MinHook still disables any remaining active target on removal.
    if (position) {
        trace.Mark("hook.pos.begin");
        const auto status = MH_RemoveHook(SetWindowPos);
        trace.Mark("hook.pos.done", DWORD(status));
    }
    if (style) {
        trace.Mark("hook.long.begin");
        const auto status = MH_RemoveHook(SetWindowLongA);
        trace.Mark("hook.long.done", DWORD(status));
    }
}
}
