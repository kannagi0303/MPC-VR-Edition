#pragma once
#include <windows.h>
#include <cstring>
#include <cwchar>

namespace EditionStatus {
// Lifetime of one connected AR input. A paused graph sends no samples, and
// VR may keep the shared status map alive after the AR process exits. This
// separate named object exists only while this connection owns its handle.
class AudioLink {
    HANDLE marker = nullptr;
    DWORD id = 0;
public:
    AudioLink() = default;
    AudioLink(const AudioLink&) = delete;
    AudioLink& operator=(const AudioLink&) = delete;
    ~AudioLink() { close(); }
    void close() noexcept {
        if (marker) CloseHandle(marker);
        marker = nullptr;
        id = 0;
    }
    void connect() noexcept {
        close();
        static volatile LONG serial = 0;
        const DWORD token = DWORD(InterlockedIncrement(&serial)) & 0xffffffu;
        if (!token) return;
        wchar_t name[96]{};
        swprintf_s(name,L"Local\\MPCEdition.AudioLink.v1.%lu.%lu",GetCurrentProcessId(),token);
        marker = CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,1,name);
        if (marker && GetLastError()!=ERROR_ALREADY_EXISTS) id=token;
        else close();
    }
    DWORD token() const noexcept { return id; }
};
enum State : BYTE { Unknown, Preparing, Active, Inapplicable, Off, Failed, Deferred, Idle };
struct Report {
    BYTE values[96]{};
    void set(unsigned slot, State value) noexcept {
        if (slot < sizeof(values)) values[slot] = value;
    }
    // Status.v1 audio has 85 setting slots. The reserved tail is a tagged
    // little-endian DWORD on Windows x64. Older writers leave it zeroed.
    void setAudioRate(DWORD hz, DWORD link=0) noexcept {
        if (hz < 32000 || hz > 192000) return;
        // Bytes 85..87 were zero in the first RATE release (heartbeat only).
        std::memcpy(values + 85, &link, 3);
        std::memcpy(values + 88, "RATE", 4);
        std::memcpy(values + 92, &hz, sizeof(hz));
    }
};
struct Record {
    volatile LONG sequence;
    DWORD magic, tick, owner;
    Report report;
};
static_assert(sizeof(Record) == 112 && offsetof(Record, report) == 16);

// Separate from the command mailbox. Each renderer publishes at most four
// snapshots per second. A competing writer costs one missed update, never a wait.
class Writer {
    HANDLE mapping = nullptr;
    Record* view = nullptr;
    Record* page = nullptr;
    DWORD last = 0;
    LONG owned = 0;
public:
    explicit Writer(unsigned index, LPCWSTR name = L"Local\\MPCEdition.Status.v1") noexcept {
        if (index > 1) return;
        const DWORD size = 2 * sizeof(Record);
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, name);
        if (!mapping) return;
        view = static_cast<Record*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, size));

        if (view) page = view + index;
    }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    // Called by the same producer as publish(). A retiring graph must not
    // clear another graph's newer snapshot during file switches.
    void clear() noexcept {
        if (owned && InterlockedCompareExchange(&page->sequence, owned | 1, owned) == owned) {
            page->magic = 0;
            InterlockedExchange(&page->sequence, LONG(DWORD(owned) + 2));
        }
        owned = 0;
    }
    ~Writer() {
        clear();
        if (view) UnmapViewOfFile(view);
        if (mapping) CloseHandle(mapping);
    }
    bool due() noexcept {
        if (!page) return false;
        const DWORD now = GetTickCount();
        if (owned && now - last < 250) return false;
        last = now;
        return true;
    }
    void publish(const Report& report) noexcept {
        if (!page) return;
        const LONG seq = page->sequence;
        if ((seq & 1) || InterlockedCompareExchange(&page->sequence, seq | 1, seq) != seq) return;
        page->magic = 0x4d505301;
        page->tick = last;
        page->owner = GetCurrentProcessId();
        page->report = report;
        owned = LONG(DWORD(seq) + 2);
        if (!owned) owned = 2;
        InterlockedExchange(&page->sequence, owned);
    }
};
}
