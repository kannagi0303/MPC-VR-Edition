// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdio>

// Opt-in, one renderer per diagnostic process. No paths or sample contents
// from the source. Workers publish only the first occurrence of each event.
// No file access on the playback path. Never overwrite an existing trace.
namespace vrstartup {
#define VR_STARTUP_EVENTS(X) \
    X(Renderer) \
    X(Connect) \
    X(PlayFirst) \
    X(WaitExtended) \
    X(WaitCardPaint) \
    X(WaitColorBegin) \
    X(WaitToneSample) \
    X(WaitToneNeutral) \
    X(WaitSceneSeed) \
    X(FirstSceneLut) \
    X(FirstSceneWithoutLut) \
    X(WaitColorReady) \
    X(WaitColorTimeout) \
    X(DeferredWait) \
    X(DeferredPlay) \
    X(UpscaleFirst) \
    X(GenerateFirst) \
    X(Run) \
    X(FirstSample) \
    X(FirstPresent) \
    X(DepthStart) \
    X(DepthWorker) \
    X(DepthGraph) \
    X(DepthReady) \
    X(DepthMfg) \
    X(DepthSr) \
    X(MfgStart) \
    X(MfgWorker) \
    X(MfgResources) \
    X(MfgBind) \
    X(MfgReady) \
    X(MfgGenerated) \
    X(MfgPresent) \
    X(SrPrime) \
    X(SrStart) \
    X(SrWorker) \
    X(SrCreated) \
    X(SrDemand) \
    X(SrBind) \
    X(SrReady) \
    X(SrOutput) \
    X(ToneStart) \
    X(ToneCode) \
    X(ToneApplied) \
    X(ColorStart) \
    X(ColorCode) \
    X(MemoryColor) \
    X(SkinTone) \
    X(LutStart) \
    X(LutWorker) \
    X(LutGraph) \
    X(LutReady) \
    X(LutInference) \
    X(LutDraw) \
    X(LutPresent) \
    X(Buffer80) \
    X(Buffer250) \
    X(Buffer500) \
    X(Buffer1000) \
    X(Buffer1500) \
    X(Buffer1900) \
    X(Buffer2000) \
    X(SrInitBegin) \
    X(SrInitEnd) \
    X(SrOpened) \
    X(SrCreateBegin) \
    X(SrCreateEnd) \
    X(SrRetry) \
    X(ToneObserved) \
    X(ToneLocked) \
    X(RouteMfg) \
    X(RouteWantSr) \
    X(RoutePostSr) \
    X(RouteNative) \
    X(RouteLarge) \
    X(RouteEqual) \
    X(RouteFormat) \
    X(RoutePostSteps) \
    X(PrimeCheck) \
    X(PrimeSlack) \
    X(SrRuntimeReuse) \
    X(SrPtsPresent) \
    X(TonePtsPresent) \
    X(LutPtsPresent) \
    X(ColorPtsPresent) \
    X(DepthPtsPresent)
#define VR_ENUM(name) name,
enum Event { VR_STARTUP_EVENTS(VR_ENUM) Count };
#undef VR_ENUM
#define VR_NAME(name) #name,
inline constexpr const char* names[] = { VR_STARTUP_EVENTS(VR_NAME) };
#undef VR_NAME
#undef VR_STARTUP_EVENTS

inline std::atomic_bool enabled{false};
inline std::atomic<LONGLONG> ticks[Count]{};
inline wchar_t path[1024]{};
inline const void* owner = nullptr;
inline LONGLONG frequency = 0;

inline bool Pending(Event e) noexcept {
    return enabled.load(std::memory_order_relaxed) && !ticks[e].load(std::memory_order_relaxed);
}
inline void Mark(Event e) noexcept {
    if (!Pending(e)) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LONGLONG empty = 0;
    ticks[e].compare_exchange_strong(empty, now.QuadPart, std::memory_order_relaxed);
}
// Correlate a successful processing call with a later successful video
// Present of that PTS. A PTS match is not a physical scanout measurement.
inline std::atomic<LONGLONG> applied[Count - SrPtsPresent][128]{};
inline std::atomic_uint cursor[Count - SrPtsPresent]{};
inline void Applied(Event match, LONGLONG pts) noexcept {
    if (!Pending(match) || pts < 0 || pts == LLONG_MAX) return;
    const auto i = match - SrPtsPresent;
    applied[i][cursor[i].fetch_add(1, std::memory_order_relaxed) % 128].store(pts + 1, std::memory_order_relaxed);
}
// Bounded CPU timestamps only. Flush in batches after playback, never
// request a GPU fence or do file I/O from Present.
inline std::atomic<LONGLONG> presents[1536]{};
inline std::atomic_uint presentCount{};
inline std::atomic<LONGLONG> paints[1536]{};
inline std::atomic_uint paintCount{};
inline void CardPaint() noexcept {
    if (!enabled.load(std::memory_order_relaxed)) return;
    Mark(WaitCardPaint);
    const auto n = paintCount.fetch_add(1, std::memory_order_relaxed);
    if (n < _countof(paints)) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        paints[n].store(now.QuadPart, std::memory_order_relaxed);
    }
}
inline void Presented(LONGLONG pts) noexcept {
    if (!enabled.load(std::memory_order_relaxed) || pts < 0 || pts == LLONG_MAX) return;
    if (presentCount.load(std::memory_order_relaxed) < _countof(presents)) {
        const auto n = presentCount.fetch_add(1, std::memory_order_relaxed);
        if (n < _countof(presents)) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            presents[n].store(now.QuadPart, std::memory_order_relaxed);
        }
    }
    for (int i = 0; i < Count - SrPtsPresent; ++i) {
        const auto e = static_cast<Event>(SrPtsPresent + i);
        if (!Pending(e) || !cursor[i].load(std::memory_order_relaxed)) continue;
        for (auto& value : applied[i]) {
            if (value.load(std::memory_order_relaxed) == pts + 1) { Mark(e); break; }
        }
    }
}
inline void Begin(const void* renderer) noexcept {
    if (owner) return;
    const auto size = GetEnvironmentVariableW(L"MPCVR_STARTUP_CSV", path, _countof(path));
    if (!size || size >= _countof(path)) return;
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    frequency = hz.QuadPart;
    owner = renderer;
    enabled.store(true);
    Mark(Renderer);
}
inline void End(const void* renderer) noexcept {
    if (owner != renderer || !enabled.exchange(false)) return;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    char buffer[8192];
    int used = sprintf_s(buffer, "event,qpc,frequency,ms\r\n");
    const auto start = ticks[Renderer].load();
    for (int i = 0; i < Count; ++i) {
        const auto qpc = ticks[i].load();
        if (!qpc) continue;
        used += sprintf_s(buffer + used, sizeof(buffer) - used, "%s,%lld,%lld,%.3f\r\n",
            names[i], qpc, frequency, 1000.0 * (qpc - start) / frequency);
    }
    DWORD written = 0;
    const auto emit = [&](const auto& samples, const char* name) {
    for (auto& tick : samples) {
        const auto qpc = tick.load(std::memory_order_relaxed);
        if (!qpc) break;
        if (used > int(sizeof(buffer)) - 128) {
            WriteFile(file, buffer, used, &written, nullptr);
            used = 0;
        }
        used += sprintf_s(buffer + used, sizeof(buffer) - used, "%s,%lld,%lld,%.3f\r\n",
            name, qpc, frequency, 1000.0 * (qpc - start) / frequency);
    }
    };
    emit(presents,"Present");
    emit(paints,"CardPaint");
    WriteFile(file, buffer, used, &written, nullptr);
    CloseHandle(file);
}
}
