// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace mfg {
struct FrameGeometry;
struct RepairTexture {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> read;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> write;
    UINT width = 0, height = 0;
    bool Ensure(ID3D11Device*, UINT w, UINT h, DXGI_FORMAT);
};

struct RepairMask {
    RepairTexture flags;
    std::array<UINT,6> mapping{}; // picture origin, extent, decoded size
};

// Borrowed from one completed bank. Never keep these across a bank reuse.
struct RepairInput {
    const RepairMask* mask = nullptr;
    ID3D11ShaderResourceView* previous = nullptr;
    ID3D11ShaderResourceView* current = nullptr;
    float phase = 0;
};

struct RepairOutput {
    ID3D11PixelShader* shader = nullptr;
    ID3D11Buffer* constants = nullptr;
    ID3D11ShaderResourceView* inputs[4]{};
};

class FrameRepair {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11ComputeShader> mask_, seeds_;
    Ptr<ID3D11PixelShader> output_;
    Ptr<ID3D11Buffer> params_;
    RepairTexture scratch_, weights_;
    bool attempted_ = false, ready_ = false;
    bool Initialize(ID3D11Device*, UINT, UINT);
public:
    bool Build(ID3D11Device*, ID3D11DeviceContext*, RepairMask&, const FrameGeometry&,
               ID3D11ShaderResourceView* flow, ID3D11ShaderResourceView* active, UINT w, UINT h);
    RepairOutput Prepare(ID3D11DeviceContext*, const RepairInput&, ID3D11ShaderResourceView* generated);
};
}
