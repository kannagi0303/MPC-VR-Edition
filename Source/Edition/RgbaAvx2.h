// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <immintrin.h>

namespace edition::rgba_avx2 {
inline constexpr auto PixelBytes = 4 * sizeof(float);
// Normalize SDR input: infinities and NaNs become +0 before clamping. Preserve
// the input bits on equality (including -0 and denormals in DAZ mode).
inline __m256 Normalize(__m256 value)
{
    const auto exponent = _mm256_set1_epi32(0x7f800000);
    const auto bits = _mm256_castps_si256(value);
    const auto invalid = _mm256_cmpeq_epi32(_mm256_and_si256(bits, exponent), exponent);
    const auto finite = _mm256_castsi256_ps(_mm256_andnot_si256(invalid, bits));
    const auto positive = _mm256_andnot_ps(_mm256_cmp_ps(finite, _mm256_setzero_ps(), _CMP_LT_OQ), finite);
    const auto one = _mm256_set1_ps(1.0f);
    return _mm256_blendv_ps(positive, one, _mm256_cmp_ps(positive, one, _CMP_GT_OQ));
}

// Each 128-bit lane holds one RGBA pixel. Transpose two groups of four in parallel.
inline __m256 LoadPair(const uint8_t* p)
{
    const auto lo = _mm_loadu_ps(reinterpret_cast<const float*>(p));
    const auto hi = _mm_loadu_ps(reinterpret_cast<const float*>(p + 4 * PixelBytes));
    return _mm256_insertf128_ps(_mm256_castps128_ps256(lo), hi, 1);
}
struct Channels { __m256 r, g, b; };

inline Channels ReadEight(const uint8_t* p)
{
    const auto a = LoadPair(p);
    const auto b = LoadPair(p + PixelBytes);
    const auto c = LoadPair(p + 2 * PixelBytes);
    const auto d = LoadPair(p + 3 * PixelBytes);
    const auto rg01 = _mm256_unpacklo_ps(a, b);
    const auto rg23 = _mm256_unpacklo_ps(c, d);
    const auto ba01 = _mm256_unpackhi_ps(a, b);
    const auto ba23 = _mm256_unpackhi_ps(c, d);
    return {
        Normalize(_mm256_shuffle_ps(rg01, rg23, _MM_SHUFFLE(1,0,1,0))),
        Normalize(_mm256_shuffle_ps(rg01, rg23, _MM_SHUFFLE(3,2,3,2))),
        Normalize(_mm256_shuffle_ps(ba01, ba23, _MM_SHUFFLE(1,0,1,0)))
    };
}
} // namespace edition::rgba_avx2
