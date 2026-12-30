// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <cstring>
#include <cwchar>

// Local opt-in: only attach to a preallocated diagnostic file beside the
// build's dist directory. No writer thread, synchronous log flush or DLL pin.
// Only lifecycle events and first-frame transitions, never sample contents.
namespace mpcvr::exit_timing {
class Recorder final {
    struct Row {
        LONG64 sequence; // negative during publication; readers ignore unfinished slots
        LONG64 instance;
        FILETIME utc;
        LARGE_INTEGER qpc;
        DWORD pid, tid, a, b;
        char stage[48];
    };
    struct Journal {
        char magic[8];
        LONG64 counter;
        LARGE_INTEGER frequency;
        Row rows[2048];
    };
    static_assert(sizeof(Row) == 96 && sizeof(Journal) == 196632);
    Journal* log_ = nullptr;
    LONG64 instance_ = 0;
    std::atomic<bool> first_{false};
    std::atomic<bool> firstPresent_{false};
    std::atomic<DWORD> presenting_{0};

    static int Fault(DWORD code) noexcept {
        return code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
    }
    static bool Accept(Journal* journal) noexcept {
        __try {
            if (std::memcmp(journal->magic, "VRXLOG01", 8)) return false;
            LARGE_INTEGER frequency{};
            if (!QueryPerformanceFrequency(&frequency)) return false;
            InterlockedExchange64(&journal->frequency.QuadPart, frequency.QuadPart);
            return true;
        } __except (Fault(GetExceptionCode())) { return false; }
    }

public:
    Recorder() = default;
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    ~Recorder() { if (log_) UnmapViewOfFile(log_); }

    void Open(HMODULE module) noexcept {
        wchar_t path[MAX_PATH]{};
        const auto length = GetModuleFileNameW(module, path, MAX_PATH);
        if (!length || length >= MAX_PATH || path[1] != L':') return;
        auto* file = std::wcsrchr(path, L'\\');
        if (!file) return;
        *file = 0;
        auto* folder = std::wcsrchr(path, L'\\');
        constexpr wchar_t suffix[] = L"\\_bin\\MPCVR-Exit-v1.bin";
        if (!folder || _wcsicmp(folder, L"\\dist") ||
            folder - path + sizeof(suffix) / sizeof(wchar_t) > MAX_PATH) return;
        std::memcpy(folder, suffix, sizeof(suffix));
        HANDLE disk = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (disk == INVALID_HANDLE_VALUE) return;
        BY_HANDLE_FILE_INFORMATION info{};
        HANDLE mapping = nullptr;
        if (GetFileInformationByHandle(disk, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            info.nNumberOfLinks == 1 && !info.nFileSizeHigh && info.nFileSizeLow == sizeof(Journal))
            mapping = CreateFileMappingW(disk, nullptr, PAGE_READWRITE, 0, 0, nullptr);
        CloseHandle(disk);
        if (!mapping) return;
        auto* view = static_cast<Journal*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Journal)));
        CloseHandle(mapping);
        if (!view) return;
        if (!Accept(view)) { UnmapViewOfFile(view); return; }
        log_ = view;
        instance_ = Mark("renderer.begin");
    }

    template<size_t N>
    LONG64 Mark(const char (&name)[N], DWORD a = 0, DWORD b = 0) noexcept {
        static_assert(N <= 48);
        if (!log_) return 0;
        __try {
            const LONG64 seq = InterlockedIncrement64(&log_->counter);
            if (seq <= 0) return 0;
            auto& row = log_->rows[seq % 2048];
            const auto prior = InterlockedCompareExchange64(&row.sequence, 0, 0);
            // Keep the reserved instance ID even when a previous player
            // died mid-write. Never steal a potentially live writer's slot.
            if (prior < 0 || prior >= seq || InterlockedCompareExchange64(&row.sequence, -seq, prior) != prior)
                return seq;
            row.instance = instance_ ? instance_ : seq;
            GetSystemTimeAsFileTime(&row.utc);
            QueryPerformanceCounter(&row.qpc);
            row.pid = GetCurrentProcessId();
            row.tid = GetCurrentThreadId();
            row.a = a;
            row.b = b;
            std::memcpy(row.stage, name, N);
            InterlockedExchange64(&row.sequence, seq);
            return seq;
        } __except (Fault(GetExceptionCode())) { return 0; }
    }

    void Connected() noexcept {
        if (log_) {
            first_.store(true, std::memory_order_relaxed);
            firstPresent_.store(true, std::memory_order_relaxed);
        }
    }
    void FirstSample() noexcept {
        if (first_.load(std::memory_order_relaxed) && first_.exchange(false, std::memory_order_relaxed))
            Mark("sample.first");
    }
    // Serialized by the existing render lock. Snapshot the active thread at
    // lifecycle boundaries without logging every frame or retry.
    bool BeginPresent() noexcept {
        if (!log_) return false;
        presenting_.store(GetCurrentThreadId(), std::memory_order_relaxed);
        return firstPresent_.load(std::memory_order_relaxed) &&
            firstPresent_.exchange(false, std::memory_order_relaxed);
    }
    void EndPresent() noexcept {
        if (log_) presenting_.store(0, std::memory_order_relaxed);
    }
    DWORD PresentThread() const noexcept { return presenting_.load(std::memory_order_relaxed); }
};

// Arm only at shutdown. The renderer owns the recorder and outlives the
// processor. Reverse member destruction gives boundaries without early resets.
struct MemberBoundary final {
    Recorder* recorder;
    char stage[32];
    ~MemberBoundary() noexcept {
        if (recorder) recorder->Mark(stage);
    }
};
}
