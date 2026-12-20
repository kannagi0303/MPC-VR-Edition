// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "FrameRepair.h"
#include "Session.h"
#include "DecodedFrameDifference.h"
#include "RepairMaskBytecode.h"
#include "RepairSeedsBytecode.h"
#include "RepairOutputBytecode.h"

namespace mfg {
namespace {
struct Constants {
    std::array<UINT,6> mapping;
    union { UINT stage; float phase; };
    UINT padding;
};
static_assert(sizeof(Constants) == 32);

void Dispatch(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader, ID3D11Buffer* cb,
              ID3D11ShaderResourceView* const (&views)[4], ID3D11UnorderedAccessView* target, UINT x, UINT y)
{
    ctx->CSSetShader(shader, nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShaderResources(0, 4, views);
    ctx->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    ctx->Dispatch(x, y, 1);
    ID3D11ShaderResourceView* empty[4]{};
    target = nullptr;
    cb = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    ctx->CSSetShaderResources(0, 4, empty);
    ctx->CSSetConstantBuffers(0, 1, &cb);
    ctx->CSSetShader(nullptr, nullptr, 0);
}
}

bool RepairTexture::Ensure(ID3D11Device* device, UINT w, UINT h, DXGI_FORMAT format)
{
    if (width == w && height == h && read && write) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> image;
    RepairTexture next;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &image)) ||
        FAILED(device->CreateShaderResourceView(image.Get(), nullptr, &next.read)) ||
        FAILED(device->CreateUnorderedAccessView(image.Get(), nullptr, &next.write))) return false;
    next.width = w;
    next.height = h;
    *this = std::move(next);
    return true;
}

bool FrameRepair::Initialize(ID3D11Device* device, UINT w, UINT h)
{
    wchar_t value[2]{};
    if (GetEnvironmentVariableW(L"MPCVR_MFG_AB_REPAIR", value, 2) == 1 && value[0] == L'0') return false;
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Constants);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(device->CreateComputeShader(RepairMaskCS, sizeof(RepairMaskCS), nullptr, &mask_)) &&
        SUCCEEDED(device->CreateComputeShader(RepairSeedsCS, sizeof(RepairSeedsCS), nullptr, &seeds_)) &&
        SUCCEEDED(device->CreatePixelShader(RepairOutputPS, sizeof(RepairOutputPS), nullptr, &output_)) &&
        SUCCEEDED(device->CreateBuffer(&cb, nullptr, &params_)) &&
        weights_.Ensure(device, w, h, DXGI_FORMAT_R16_FLOAT);
}

bool FrameRepair::Build(ID3D11Device* device, ID3D11DeviceContext* ctx, RepairMask& mask,
                        const FrameGeometry& geometry, ID3D11ShaderResourceView* flow,
                        ID3D11ShaderResourceView* active, UINT w, UINT h)
{
    const auto& rect = geometry.picture;
    const UINT width = rect.right - rect.left, height = rect.bottom - rect.top;
    const UINT dx = geometry.crop.right - geometry.crop.left, dy = geometry.crop.bottom - geometry.crop.top;
    // Each decoded tile must cover at least eight pixels for the seed rim.
    if (!dx || !dy || width < dx || height < dy || rect.left < 0 || rect.top < 0 ||
        rect.right > LONG(w) || rect.bottom > LONG(h)) return false;
    if (!attempted_) {
        attempted_ = true;
        ready_ = Initialize(device, w, h);
    }
    if (!ready_) return false;
    const UINT cols = (dx+7)/8, rows = (dy+7)/8;
    if (!mask.flags.Ensure(device, cols, rows, DXGI_FORMAT_R8_UINT) ||
        !scratch_.Ensure(device, cols, rows, DXGI_FORMAT_R8_UINT)) return false;
    mask.mapping = {UINT(rect.left), UINT(rect.top), width, height, dx, dy};
    Constants data{};
    data.mapping = mask.mapping;
    for (UINT stage = 0; stage < 3; ++stage) {
        data.stage = stage;
        ctx->UpdateSubresource(params_.Get(), 0, nullptr, &data, 0, 0);
        ID3D11ShaderResourceView* views[]{flow, geometry.differences->view, active,
            stage == 0 ? nullptr : stage == 1 ? mask.flags.read.Get() : scratch_.read.Get()};
        auto& target = stage == 1 ? scratch_ : mask.flags;
        Dispatch(ctx, mask_.Get(), params_.Get(), views, target.write.Get(), (cols+7)/8, (rows+7)/8);
    }
    return true;
}

RepairOutput FrameRepair::Prepare(ID3D11DeviceContext* ctx, const RepairInput& input,
                                  ID3D11ShaderResourceView* generated)
{
    if (!ready_ || !input.mask || !generated || !input.previous || !input.current) return {};
    Constants data{};
    data.mapping = input.mask->mapping;
    data.phase = input.phase;
    ctx->UpdateSubresource(params_.Get(), 0, nullptr, &data, 0, 0);
    auto* mask = input.mask->flags.read.Get();
    ID3D11ShaderResourceView* views[]{generated, input.previous, input.current, mask};
    Dispatch(ctx, seeds_.Get(), params_.Get(), views, weights_.write.Get(),
             (weights_.width+15)/16, (weights_.height+7)/8);
    return {output_.Get(), params_.Get(), {input.previous, input.current, mask, weights_.read.Get()}};
}
} // namespace mfg
