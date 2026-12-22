// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <stdexcept>
namespace framegen {
// Fixed virtual camera. NVOFA includes camera motion in screen space.
struct DlssCaptureCamera {
    static constexpr float Near=.1f, Far=1000.f, Depth=.5f;
    using Matrix=std::array<std::array<float,4>,4>;
    Matrix viewToClip{},clipToView{};
    // Depth Pro 2 exports q = (f_px / width) / Z. The adapter fixes f_px to width.
    static constexpr float FocalRatio = 1.f;
    static constexpr float A = -Near / (Far - Near);
    static constexpr float B = Near * Far / (Far - Near);
    // Geometric midpoint of the clipping distances for a missing depth map.
    static constexpr float FlatZ = 10.f;
    static constexpr float FlatDepth = A + B / FlatZ;
    static constexpr std::array<float, 2> ReverseZ{B / FocalRatio, A};
    float verticalFov = 1.04719755f;

    explicit DlssCaptureCamera(float aspect, bool perspective = false) {
        if (!std::isfinite(aspect) || aspect<=0) throw std::invalid_argument("Invalid DLSS FG aspect ratio");
        if (perspective) {
            // Left-handed row vectors, clip.z = A*Z+B, clip.w = Z.
            const float sx = 2.f * FocalRatio, sy = sx * aspect;
            verticalFov = 2.f * std::atan(1.f / sy);
            viewToClip[0][0] = sx;
            viewToClip[1][1] = sy;
            viewToClip[2][2] = A;
            viewToClip[2][3] = 1.f;
            viewToClip[3][2] = B;
            clipToView[0][0] = 1.f / sx;
            clipToView[1][1] = 1.f / sy;
            clipToView[2][3] = 1.f / B;
            clipToView[3][2] = 1.f;
            clipToView[3][3] = -A / B;
            return;
        }
        viewToClip[0][0]=1.f/aspect;viewToClip[1][1]=1;
        viewToClip[2][2]=1.f/(Near-Far);viewToClip[3][2]=Far/(Far-Near);viewToClip[3][3]=1;
        clipToView[0][0]=aspect;clipToView[1][1]=1;
        clipToView[2][2]=Near-Far;clipToView[3][2]=Far;clipToView[3][3]=1;
    }
};
}
