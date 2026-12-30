// SPDX-License-Identifier: GPL-3.0-or-later
#include "SvdLutInput.h"
#include "SvdLutTemporalStatistics.h"
#include "RgbaAvx2.h"

namespace svdlut::input {
bool ReadPlanarAvx2(const uint8_t* data, size_t pitch, std::array<float, 3 * Size * Size>& image)
{
    static_assert(Size % 8 == 0);
    if (!data || pitch < MinPitch) return false;
    constexpr size_t plane = Size * Size;
    for (unsigned y = 0; y < Size; ++y) {
        const auto* row = data + y * pitch;
        for (unsigned x = 0; x < Size; x += 8) {
            const auto rgb = edition::rgba_avx2::ReadEight(row + x * PixelBytes);
            auto* out = image.data() + y * Size + x;
            _mm256_storeu_ps(out, rgb.r);
            _mm256_storeu_ps(out + plane, rgb.g);
            _mm256_storeu_ps(out + 2 * plane, rgb.b);
        }
    }
    return true;
}
} // namespace svdlut::input

namespace svdlut::temporal {
bool BuildColorFeaturesAvx2(std::span<const float> packed, Features& result)
{
    if (packed.size() != PackedValues) return false;
    constexpr size_t layerSize = LutWidth * LutWidth * 4;
    static_assert(EdgeVariants % 2 == 0 && LutLayers == EdgeVariants * 3);
    // One RGBA texel per lane, two spatial variants at once. Keep the
    // interpolation order of BuildColorFeatures, including the final clamp.
    for (size_t variant = 0; variant < EdgeVariants; variant += 2) {
        const auto plane = [&](size_t layer, float u, float v) {
            const float x = ClampUnit(u) * float(LutWidth - 1);
            const float y = ClampUnit(v) * float(LutWidth - 1);
            const size_t x0 = size_t(x), y0 = size_t(y);
            const size_t x1 = (std::min)(x0 + 1, LutWidth - 1);
            const size_t y1 = (std::min)(y0 + 1, LutWidth - 1);
            const auto tx = _mm256_set1_ps(x - float(x0));
            const auto ty = _mm256_set1_ps(y - float(y0));
            const auto tap = [&](size_t col, size_t row) {
                const auto* p = packed.data() + (variant * 3 + layer) * layerSize + (row * LutWidth + col) * 4;
                return _mm256_set_m128(_mm_loadu_ps(p + 3 * layerSize), _mm_loadu_ps(p));
            };
            const auto a = tap(x0, y0), b = tap(x1, y0), c = tap(x0, y1), d = tap(x1, y1);
            const auto top = _mm256_add_ps(a, _mm256_mul_ps(tx, _mm256_sub_ps(b, a)));
            const auto bottom = _mm256_add_ps(c, _mm256_mul_ps(tx, _mm256_sub_ps(d, c)));
            return _mm256_add_ps(top, _mm256_mul_ps(ty, _mm256_sub_ps(bottom, top)));
        };
        for (size_t i = 0; i < ProbeCount; ++i) {
            const auto& rgb = ColorProbes[i];
            const auto rg = plane(0, rgb[0], rgb[1]);
            const auto rb = plane(1, rgb[0], rgb[2]);
            const auto gb = plane(2, rgb[1], rgb[2]);
            alignas(32) float pair[8];
            _mm256_store_ps(pair, _mm256_add_ps(_mm256_add_ps(rg, rb), gb));
            for (size_t c = 0; c < 3; ++c) {
                result[(variant * ProbeCount + i) * 3 + c] = ClampUnit(pair[c]);
                result[((variant + 1) * ProbeCount + i) * 3 + c] = ClampUnit(pair[4 + c]);
            }
        }
    }
    return true;
}
} // namespace svdlut::temporal
