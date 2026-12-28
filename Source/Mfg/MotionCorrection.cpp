// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "MotionCorrection.h"
#include "Session.h"
#include "Utils/Util.h"
#include "DecodedFrameDifference.h"
#include "DLSS/DlssOpticalFlow.h"
#include "MotionCorrectionBytecode.h"

namespace mfg {
bool MotionCorrection::Initialize(ID3D11Device* device, UINT width, UINT height)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16_SINT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(uploaded_);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxAnisotropy = 1;
    return SUCCEEDED(device->CreateComputeShader(MfgCorrectionCS, sizeof(MfgCorrectionCS), nullptr, &shader_)) &&
        SUCCEEDED(device->CreateBuffer(&cb, nullptr, &params_)) &&
        SUCCEEDED(device->CreateSamplerState(&sampler, &linear_)) &&
        SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) &&
        SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, &result_)) &&
        SUCCEEDED(device->CreateUnorderedAccessView(texture.Get(), nullptr, &output_));
}

ID3D11ShaderResourceView* MotionCorrection::Filter(ID3D11Device* device, ID3D11DeviceContext* context,
    const CDlssOpticalFlow& flow, ID3D11ShaderResourceView* active, const FrameGeometry& geometry,
    const RECT& picture, int64_t previous, int64_t current, Direction direction)
{
    const bool reverse = direction == Direction::PreviousToCurrent;
    auto* raw = reverse ? flow.BackwardFlow() : flow.ForwardFlow();
    if (!raw) return nullptr;
    // Tiles contain absolute differences. Their timestamps stay chronological.
    const auto* tiles = geometry.differences;
    if (!tiles || !tiles->view || tiles->previous != previous || tiles->current != current ||
        !EqualRect(&tiles->visible, &geometry.crop) || IsRectEmpty(&picture) ||
        !active || !flow.CurrentFrame() || !flow.PreviousFrame() || flow.GridSize() < 2)
        return raw;

    if (!attempted_) {
        attempted_ = true;
        if (!Initialize(device, flow.OutputWidth(), flow.OutputHeight())) {
            output_.Reset();
            DLog(L"MFG motion correction unavailable. Keeping original motion vectors.");
        }
    }
    if (!output_) return raw;

    const std::array<LONG,8> values{picture.left, picture.top, picture.right, picture.bottom,
        geometry.crop.right - geometry.crop.left, geometry.crop.bottom - geometry.crop.top,
        int(flow.GridSize()), tiles->nextView ? 1L : 0L};
    if (values != uploaded_) {
        context->UpdateSubresource(params_.Get(), 0, nullptr, values.data(), 0, 0);
        uploaded_ = values;
    }
    auto* cb = params_.Get();
    auto* sampler = linear_.Get();
    auto* target = output_.Get();
    // A vector is anchored in its own source image. Do not negate it.
    ID3D11ShaderResourceView* inputs[]{raw, tiles->view, active,
        reverse ? flow.PreviousFrame() : flow.CurrentFrame(),
        reverse ? flow.CurrentFrame() : flow.PreviousFrame(), tiles->nextView};
    context->CSSetShader(shader_.Get(), nullptr, 0);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->CSSetSamplers(0, 1, &sampler);
    context->CSSetShaderResources(0, ARRAYSIZE(inputs), inputs);
    context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    context->Dispatch((flow.OutputWidth()+7)/8, (flow.OutputHeight()+7)/8, 1);

    ID3D11ShaderResourceView* empty[ARRAYSIZE(inputs)]{};
    target = nullptr;
    cb = nullptr;
    sampler = nullptr;
    context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    context->CSSetShaderResources(0, ARRAYSIZE(empty), empty);
    context->CSSetSamplers(0, 1, &sampler);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->CSSetShader(nullptr, nullptr, 0);
    return result_.Get();
}
} // namespace mfg
