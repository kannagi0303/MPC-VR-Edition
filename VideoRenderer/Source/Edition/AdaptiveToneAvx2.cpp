// SPDX-License-Identifier: GPL-3.0-or-later
#include "AdaptiveToneShot.h"
#include "RgbaAvx2.h"

namespace edition::adaptive_tone {
Observation ReadObservationAvx2(const float* pixels, size_t strideFloats)
{
    constexpr auto width = SampleWidth / TileSize;
    constexpr auto height = SampleHeight / TileSize;
    static_assert(width % 8 == 0 && SampleWidth % TileSize == 0 && SampleHeight % TileSize == 0);
    const auto inv = _mm256_set1_ps(1.f / (width * height));
    Observation o;
    for (unsigned y = 0; y < SampleHeight; ++y) {
        const auto* row = pixels + y * strideFloats;
        for (unsigned x = 0; x < SampleWidth; x += 8) {
            const auto rgb = rgba_avx2::ReadEight(reinterpret_cast<const uint8_t*>(row + 4 * x));
            const auto rg = _mm256_add_ps(_mm256_mul_ps(rgb.r, _mm256_set1_ps(.2126f)),
                                          _mm256_mul_ps(rgb.g, _mm256_set1_ps(.7152f)));
            const auto luma = _mm256_add_ps(rg, _mm256_mul_ps(rgb.b, _mm256_set1_ps(.0722f)));
            // Luma is nonnegative. Saturate the bin for white after conversion.
            const auto bins = _mm256_cvttps_epi32(_mm256_mul_ps(luma, _mm256_set1_ps(256.f)));
            alignas(32) int index[8];
            alignas(32) float r[8], g[8], b[8];
            _mm256_store_si256(reinterpret_cast<__m256i*>(index), _mm256_min_epi32(bins, _mm256_set1_epi32(255)));
            _mm256_store_ps(r, _mm256_mul_ps(rgb.r, inv));
            _mm256_store_ps(g, _mm256_mul_ps(rgb.g, inv));
            _mm256_store_ps(b, _mm256_mul_ps(rgb.b, inv));
            // Repeated bins must count every pixel. Keep the scalar accumulation order.
            auto* tile = o.tiles.data() + 3 * ((y / height) * TileSize + x / width);
            for (unsigned i = 0; i < 8; ++i) {
                ++o.histogram[index[i]];
                tile[0] += r[i];
                tile[1] += g[i];
                tile[2] += b[i];
            }
        }
    }
    return o;
}
} // namespace edition::adaptive_tone
