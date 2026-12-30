#pragma once
#include <windows.h>

// Local session, x64 only. Mirrors ControlCenter/src/live.rs. All words are
// aligned DWORDs. A reader never retries or waits on the publishing process.
namespace EditionLive {
// Statistics are immediately persisted by Control Center. A single aligned
// x64 word holds four flags and a 28-bit change counter. Existing state on
// attachment belongs to a prior save: use the renderer's registry snapshot.
class StatisticsReader final {
    HANDLE mapping_ = nullptr;
    volatile const DWORD* word_ = nullptr;
    DWORD last_ = 0;
public:
    explicit StatisticsReader(LPCWSTR name = L"Local\\MPCEdition.Stats.v1") noexcept {
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            sizeof(DWORD), name);
        if (mapping_) {
            word_ = static_cast<const DWORD*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, sizeof(DWORD)));
            if (word_) last_ = *word_;
        }
    }
    StatisticsReader(const StatisticsReader&) = delete;
    StatisticsReader& operator=(const StatisticsReader&) = delete;
    ~StatisticsReader() {
        if (word_) UnmapViewOfFile(const_cast<const DWORD*>(word_));
        if (mapping_) CloseHandle(mapping_);
    }
    bool poll(DWORD& flags) noexcept {
        if (!word_) return false;
        const DWORD current = *word_;
        if (current == last_) return false;
        last_ = current;
        flags = current & 15u;
        return true;
    }
};

struct Frame {
    DWORD mode = 0;
    DWORD values[10]{};
};
class Reader final {
    struct Record {
        DWORD sequence, tick, mode, values[10], magic;
    };
    static_assert(sizeof(Record) == 56, "Live protocol v1");
    HANDLE mapping_ = nullptr;
    volatile const Record* slots_ = nullptr;
    const unsigned page_;
    DWORD last_ = 0, saved_ = 0;
    bool active_ = false;

    static bool read(const volatile Record& r, DWORD seq, Frame& f, unsigned page) noexcept {
        if (!seq || (seq & 1u)) return false;
        MemoryBarrier();
        Frame tmp{};
        tmp.mode = r.mode;
        if (tmp.mode > 2 || r.magic != 0x4D504301u) return false;
        for (unsigned i = 0; i < 10; ++i) {
            const DWORD v = r.values[i];
            const bool toggle = page ? i % 2 == 0 : i == 0;
            if (v > (toggle ? 1u : 100u)) return false;
            tmp.values[i] = v;
        }
        MemoryBarrier();
        if (r.sequence != seq) return false;
        f = tmp;
        return true;
    }
public:
    explicit Reader(unsigned page) noexcept : page_(page) {
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(3 * sizeof(Record)), L"Local\\MPCEdition.Live.v1");
        if (mapping_) {
            slots_ = static_cast<const Record*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 3 * sizeof(Record)));
            if (slots_) saved_ = slots_[2].sequence;
        }
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader() {
        if (slots_) UnmapViewOfFile(const_cast<const Record*>(slots_));
        if (mapping_) CloseHandle(mapping_);
    }
    bool poll(Frame& f) noexcept {
        if (!slots_) return false;
        if (!page_) {
            // A subsequent preview must not overwrite a pending Apply.
            const DWORD saved = slots_[2].sequence;
            if (saved != saved_ && read(slots_[2], saved, f, 0) && f.mode == 2) {
                saved_ = saved;
                active_ = false;
                last_ = 0;
                return true;
            }
        }
        const auto& r = slots_[page_];
        const DWORD seq = r.sequence;
        if (seq == last_ && !active_) return false;
        const DWORD tick = r.tick;
        const bool expired = GetTickCount() - tick > 3000u;
        if (expired && !active_ && r.mode == 1) return false;
        if (seq != last_ && read(r, seq, f, page_)) {
            if (f.mode == 1 && !expired) {
                last_ = seq;
                active_ = true;
                return true;
            }
            if (f.mode != 1) {
                last_ = seq;
                const bool notify = active_ || (page_ && f.mode == 2);
                active_ = false;
                if (!page_) f.mode = 0;
                return notify;
            }
        } else if (!expired) return false;
        if (!active_) return false;
        active_ = false;
        last_ = 0;
        f = Frame{};
        return true;
    }
};
}
