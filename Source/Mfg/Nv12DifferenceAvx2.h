// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace mfg {
struct LocalDifference {
    unsigned sum = 0;
    unsigned over16 = 0;

    LocalDifference operator+(LocalDifference other) const {
        return {sum + other.sum, over16 + other.over16};
    }
};

// Four consecutive 8-pixel tiles, starting on an even chroma boundary.
// Returns the number of pixels over 8 across all four tiles.
unsigned MeasureNv12TilesAvx2(const uint8_t* a, const uint8_t* b, const uint8_t* uvA,
    const uint8_t* uvB, size_t pitch, unsigned firstY, unsigned rows, LocalDifference (&tiles)[4]);
} // namespace mfg
