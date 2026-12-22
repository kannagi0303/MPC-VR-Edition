// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
struct ID3D11ShaderResourceView;

// Borrowed for the generated surface draw only. Never keep a cache-slot view here.
struct DepthPhase {
    ID3D11ShaderResourceView* motion = nullptr; // B to A, working pixels
    ID3D11ShaderResourceView* active = nullptr;
    int64_t a = -1, b = -1;
    uint64_t generation = 0;
    float t = 0;
};
