// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

namespace mfg {
struct FlowTexture {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> read;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> write;
    UINT width = 0, height = 0;
    bool Ensure(ID3D11Device*, UINT w, UINT h, DXGI_FORMAT);
};

struct FlowField {
    FlowTexture vectors;
    int64_t duration = 0; // Original PTS delta, in 100 ns ticks; follows the grid on swap.
    std::array<UINT,6> mapping{}; // picture origin, exclusive limit, grid size
};

enum class FlowMaskPass { Direct, Store, Reuse };

// Borrowed from one completed bank. Never keep these across a bank reuse.
struct FlowInput {
    const FlowField* field = nullptr;
    ID3D11ShaderResourceView* previous = nullptr;
    ID3D11ShaderResourceView* current = nullptr;
    ID3D11ShaderResourceView* active = nullptr; // Belongs to this pair, not the lookahead bank.
    float phase = 0;
    FlowMaskPass maskPass = FlowMaskPass::Direct;
};

// Per-bank fields survive until all phases are drawn. Mask and edge scratch
// are only valid within a single, sequential DrawFlowGroup invocation.
class FlowInterpolation {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11ComputeShader> pack_, mask_, warp_;
    Ptr<ID3D11Buffer> params_;
    FlowTexture occlusion_;
    Ptr<ID3D11ComputeShader> store_, reuse_;
    FlowTexture edges_;
    bool edgesTried_ = false;
    bool tried_ = false, ready_ = false;
    bool Initialize(ID3D11Device*, UINT cols, UINT rows);
public:
    bool PrepareEdges(ID3D11Device*);
    bool Capture(ID3D11Device*, ID3D11DeviceContext*, FlowField&, RECT,
        ID3D11ShaderResourceView* ba, ID3D11ShaderResourceView* ab, ID3D11ShaderResourceView* active, UINT w, UINT h);
    void Interpolate(ID3D11DeviceContext*, const FlowInput&, FlowTexture& target,
        ID3D11ShaderResourceView* history, ID3D11ShaderResourceView* future);
};
}
