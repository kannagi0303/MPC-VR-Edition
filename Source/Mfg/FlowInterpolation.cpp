// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "FlowInterpolation.h"
#include "Utils/Util.h"
#include "FlowPackBytecode.h"
#include "FlowOcclusionBytecode.h"
#include "FlowOcclusionStoreBytecode.h"
#include "FlowOcclusionReuseBytecode.h"
#include "FlowInterpolateBytecode.h"

namespace mfg {
namespace {
struct Constants {
    std::array<UINT,6> mapping; // origin, exclusive bottom right, vector grid
    UINT time256, useExtra;
};

void Run(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader, ID3D11Buffer* params,
         const std::array<ID3D11ShaderResourceView*,7>& views, FlowTexture& out,
         ID3D11UnorderedAccessView* edges = nullptr)
{
    ID3D11UnorderedAccessView* targets[]{out.write.Get(), edges};
    const UINT count = edges ? 2u : 1u;
    ctx->CSSetShader(shader,nullptr,0);
    ctx->CSSetConstantBuffers(0,1,&params);
    ctx->CSSetShaderResources(0,UINT(views.size()),views.data());
    ctx->CSSetUnorderedAccessViews(0,count,targets,nullptr);
    ctx->Dispatch((out.width+7)/8,(out.height+7)/8,1);
    std::array<ID3D11ShaderResourceView*,7> empty{};
    targets[0] = targets[1] = nullptr;
    params = nullptr;
    ctx->CSSetUnorderedAccessViews(0,count,targets,nullptr);
    ctx->CSSetShaderResources(0,UINT(empty.size()),empty.data());
    ctx->CSSetConstantBuffers(0,1,&params);
    ctx->CSSetShader(nullptr,nullptr,0);
}
}

bool FlowTexture::Ensure(ID3D11Device* device, UINT w, UINT h, DXGI_FORMAT format)
{
    if (width == w && height == h && read && write) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> image;
    FlowTexture next;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &image)) ||
        FAILED(device->CreateShaderResourceView(image.Get(), nullptr, &next.read)) ||
        FAILED(device->CreateUnorderedAccessView(image.Get(), nullptr, &next.write))) return false;
    next.width = w;
    next.height = h;
    *this = std::move(next);
    return true;
}

bool FlowInterpolation::Initialize(ID3D11Device* d, UINT cols, UINT rows)
{
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Constants);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(d->CreateComputeShader(FlowPackCS,sizeof(FlowPackCS),nullptr,&pack_)) &&
        SUCCEEDED(d->CreateComputeShader(FlowOcclusionCS,sizeof(FlowOcclusionCS),nullptr,&mask_)) &&
        SUCCEEDED(d->CreateComputeShader(FlowInterpolateCS,sizeof(FlowInterpolateCS),nullptr,&warp_)) &&
        SUCCEEDED(d->CreateBuffer(&cb,nullptr,&params_)) &&
        occlusion_.Ensure(d,2*cols,rows,DXGI_FORMAT_R32_UINT);
}

bool FlowInterpolation::PrepareEdges(ID3D11Device* d)
{
    // Optional, once per fixed-size session. Publish only a complete set.
    if (edgesTried_) return edges_.read.Get() != nullptr;
    edgesTried_ = true;
    Ptr<ID3D11ComputeShader> store, reuse;
    if (FAILED(d->CreateComputeShader(FlowOcclusionStoreCS,sizeof(FlowOcclusionStoreCS),nullptr,&store)) ||
        FAILED(d->CreateComputeShader(FlowOcclusionReuseCS,sizeof(FlowOcclusionReuseCS),nullptr,&reuse)) ||
        !edges_.Ensure(d,occlusion_.width,occlusion_.height,DXGI_FORMAT_R32_UINT)) {
        DLog(L"Flow edge reuse unavailable. Computing occlusion per phase.");
        return false;
    }
    store_ = std::move(store);
    reuse_ = std::move(reuse);
    return true;
}

bool FlowInterpolation::Capture(ID3D11Device* d, ID3D11DeviceContext* ctx, FlowField& bank, RECT picture,
    ID3D11ShaderResourceView* ba, ID3D11ShaderResourceView* ab, ID3D11ShaderResourceView* active, UINT w, UINT h)
{
    if (!ba || !ab || !active || w<24 || h<24 || IsRectEmpty(&picture)) return false;
    const UINT cols = (w+7)/8-1, rows = (h+7)/8-1;
    if (!tried_) {
        tried_ = true;
        ready_ = Initialize(d,cols,rows);
        if (!ready_) DLog(L"Full-frame optical flow interpolation unavailable.");
    }
    if (!ready_ || !bank.vectors.Ensure(d,cols,rows,DXGI_FORMAT_R16G16B16A16_SINT)) return false;
    bank.mapping = {UINT(picture.left),UINT(picture.top),UINT(picture.right),UINT(picture.bottom),cols,rows};
    Constants data{bank.mapping,0,0};
    ctx->UpdateSubresource(params_.Get(),0,nullptr,&data,0,0);
    Run(ctx,pack_.Get(),params_.Get(),{ba,ab,nullptr,nullptr,nullptr,nullptr,active},bank.vectors);
    return true;
}

void FlowInterpolation::Interpolate(ID3D11DeviceContext* ctx, const FlowInput& input, FlowTexture& target,
    ID3D11ShaderResourceView* history, ID3D11ShaderResourceView* future)
{
    auto* field = input.field->vectors.read.Get();
    Constants data{input.field->mapping,UINT(input.phase*256.f+.5f),UINT(history && future)};
    ctx->UpdateSubresource(params_.Get(),0,nullptr,&data,0,0);
    const UINT clear[4]{};
    ctx->ClearUnorderedAccessViewUint(occlusion_.write.Get(),clear);
    auto* shader = mask_.Get();
    ID3D11ShaderResourceView* cached = nullptr;
    ID3D11UnorderedAccessView* save = nullptr;
    if (input.maskPass == FlowMaskPass::Store) {
        shader = store_.Get();
        save = edges_.write.Get();
    } else if (input.maskPass == FlowMaskPass::Reuse) {
        shader = reuse_.Get();
        cached = edges_.read.Get();
    }
    Run(ctx,shader,params_.Get(),{field,cached,nullptr,nullptr,nullptr,nullptr,input.active},occlusion_,save);
    Run(ctx,warp_.Get(),params_.Get(),{field,history,future,occlusion_.read.Get(),
        input.previous,input.current,input.active},target);
}
}
