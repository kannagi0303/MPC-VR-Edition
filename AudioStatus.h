#pragma once
#include <windows.h>

// Only a renderer in the same host process may contribute a playback badge.
// An aligned word publishes producer, heartbeat and kind atomically. No waits.
namespace EditionAudio {
class Channel {
    HANDLE mapping_ = nullptr;
protected:
    volatile LONG64* word_ = nullptr;
    Channel() noexcept {
        wchar_t name[80]{};
        swprintf_s(name, L"Local\\MPCEdition.AudioStatus.v1.%lu", GetCurrentProcessId());
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 8, name);
        if (mapping_) word_ = static_cast<volatile LONG64*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 8));
    }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    ~Channel() {
        if (word_) UnmapViewOfFile(const_cast<const LONG64*>(word_));
        if (mapping_) CloseHandle(mapping_);
    }
};
class Writer final : private Channel {
    LONG64 last_ = 0;
public:
    void publish(unsigned code) noexcept {
        if (!word_) return;
        if (!code) {
            if (last_) InterlockedCompareExchange64(word_, 0, last_);
            last_ = 0;
            return;
        }
        const DWORD now = GetTickCount();
        if ((last_ & 15) == code && now - DWORD(last_ >> 32) < 200) return;
        last_ = LONG64((ULONGLONG(now) << 32) | (DWORD(ULONG_PTR(this)) & 0xfffffff0u) | (code & 15));
        InterlockedExchange64(word_, last_);
    }
    ~Writer() { publish(0); }
};
class Reader final : private Channel {
public:
    unsigned poll() const noexcept {
        if (!word_) return 0;
        const auto value = *word_;
        return GetTickCount() - DWORD(value >> 32) <= 1500 ? unsigned(value & 15) : 0;
    }
};
}
