// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <atltypes.h>

namespace edition::fixes {

// A recycled surface or a different queue entry can have the same address and bounds.
// The existing subtitle queue still owns publication of the pixels and their revision.
struct SubtitleContent {
    std::uint64_t revision = 0;

    void Written() noexcept {
        static std::atomic<std::uint64_t> sequence{0};
        revision = sequence.fetch_add(1, std::memory_order_relaxed) + 1;
    }
};

// One entry per output texture. Never retain a surface, GPU reference or pixel copy.
class SubtitleUpload final { // [VRF-subtitle-upload]
    std::uint64_t revision = 0;
    CRect uploaded{0, 0, 0, 0};

public:
    void Reset() noexcept { revision = 0; }

    bool Begin(const SubtitleContent& content, const CRect& area) noexcept {
        if (revision && revision == content.revision && uploaded == area) {
            return false;
        }
        // A failed WRITE_DISCARD must not authorize reuse of the previous image.
        Reset();
        return true;
    }

    void Commit(const SubtitleContent& content, const CRect& area) noexcept {
        uploaded = area;
        revision = content.revision;
    }
};

} // namespace edition::fixes
