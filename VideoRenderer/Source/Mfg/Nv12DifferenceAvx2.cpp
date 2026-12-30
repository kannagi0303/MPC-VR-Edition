// SPDX-License-Identifier: GPL-3.0-or-later
#include "Nv12DifferenceAvx2.h"
#include <immintrin.h>

namespace mfg {
namespace {
inline __m256i Differences(const uint8_t* a, const uint8_t* b)
{
    const auto x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a));
    const auto y = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b));
    return _mm256_or_si256(_mm256_subs_epu8(x, y), _mm256_subs_epu8(y, x));
}
}

unsigned MeasureNv12TilesAvx2(const uint8_t* a, const uint8_t* b, const uint8_t* uvA,
    const uint8_t* uvB, size_t pitch, unsigned firstY, unsigned rows, LocalDifference (&tiles)[4])
{
    const auto zero = _mm256_setzero_si256();
    auto sums = zero, over8 = zero, over16 = zero;
    for (unsigned y = firstY; y < firstY + rows; ++y) {
        const auto uv = Differences(uvA + (y / 2) * pitch, uvB + (y / 2) * pitch);
        const auto yDiff = Differences(a + y * pitch, b + y * pitch);
        const auto uvMax = _mm256_max_epu8(uv, _mm256_or_si256(_mm256_slli_epi16(uv, 8), _mm256_srli_epi16(uv, 8)));
        const auto delta = _mm256_max_epu8(yDiff, uvMax);
        sums = _mm256_add_epi64(sums, _mm256_sad_epu8(delta, zero));
        // Each true byte is -1. At most eight rows contribute to a lane.
        over8 = _mm256_sub_epi8(over8, _mm256_cmpeq_epi8(_mm256_max_epu8(delta, _mm256_set1_epi8(9)), delta));
        over16 = _mm256_sub_epi8(over16, _mm256_cmpeq_epi8(_mm256_max_epu8(delta, _mm256_set1_epi8(17)), delta));
    }
    alignas(32) uint64_t sum[4], count8[4], count16[4];
    _mm256_store_si256(reinterpret_cast<__m256i*>(sum), sums);
    _mm256_store_si256(reinterpret_cast<__m256i*>(count8), _mm256_sad_epu8(over8, zero));
    _mm256_store_si256(reinterpret_cast<__m256i*>(count16), _mm256_sad_epu8(over16, zero));
    unsigned total = 0;
    for (unsigned i = 0; i < 4; ++i) {
        tiles[i] = {unsigned(sum[i]), unsigned(count16[i])};
        total += unsigned(count8[i]);
    }
    return total;
}
} // namespace mfg
