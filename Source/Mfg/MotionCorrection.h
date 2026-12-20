// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

class CDlssOpticalFlow;

namespace mfg {
struct FrameGeometry;

// Session-local scratch. MfgVectors consumes the result before the next
// dispatch on the same immediate context. No bank retains these views.
class MotionCorrection {
    template<class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    ComPtr<ID3D11ComputeShader> shader_;
    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11SamplerState> linear_;
    ComPtr<ID3D11ShaderResourceView> result_;
    ComPtr<ID3D11UnorderedAccessView> output_;
    std::array<LONG,8> uploaded_{};
    bool attempted_ = false;
    bool Initialize(ID3D11Device* device, UINT width, UINT height);
public:
    ID3D11ShaderResourceView* Filter(ID3D11Device* device, ID3D11DeviceContext* context,
        const CDlssOpticalFlow& flow, ID3D11ShaderResourceView* active, const FrameGeometry& geometry,
        const RECT& picture, int64_t previous, int64_t current);
};
} // namespace mfg
