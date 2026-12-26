// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CadencePreview.h"
#include <d3d11.h>
#include <cstring>
#include <wrl/client.h>

namespace mfg {
class CadenceReadback {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> compact_;
    bool packed_ = false;
    unsigned width_ = 0;
public:
    bool Pack(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Buffer* gpu) {
        static_assert(LumaSketch::Columns == 128 && LumaSketch::Rows == 32);
        if (!compact_) {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = 4096;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateBuffer(&desc, nullptr, &compact_))) return false;
        }
        context->CopyResource(compact_.Get(), gpu);
        packed_ = true;
        return true;
    }

    bool Submit(ID3D11Device* device, ID3D11DeviceContext* context,
                ID3D11Texture2D* source, UINT slice, const RECT& r) {
        D3D11_TEXTURE2D_DESC desc{};
        packed_ = false;
        source->GetDesc(&desc);
        if (desc.Format != DXGI_FORMAT_NV12 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 ||
            slice >= desc.ArraySize || r.left < 0 || r.top < 0 ||
            UINT(r.right) > desc.Width || UINT(r.bottom) > desc.Height ||
            r.right-r.left < 8 || r.bottom-r.top < int(2*LumaSketch::Rows) ||
            ((r.left | r.right | r.top | r.bottom) & 1)) return false;
        const auto width = UINT(r.right-r.left);
        if (staging_ && width_ != width) staging_.Reset();
        if (!staging_) {
            D3D11_TEXTURE2D_DESC dest{};
            dest.Width = width;
            dest.Height = 2*LumaSketch::Rows;
            dest.Format = DXGI_FORMAT_NV12;
            dest.ArraySize = dest.MipLevels = dest.SampleDesc.Count = 1;
            dest.Usage = D3D11_USAGE_STAGING;
            dest.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&dest, nullptr, &staging_))) return false;
            width_ = width;
        }
        for (unsigned y = 0; y < LumaSketch::Rows; ++y) {
            const auto top = UINT(r.top) + LumaSketch::Row(y, r.bottom-r.top);
            const D3D11_BOX box{UINT(r.left), top, 0, UINT(r.right), top+2, 1};
            context->CopySubresourceRegion(staging_.Get(), 0, 0, 2*y, 0, source, slice, &box);
        }
        return true;
    }

    bool TryRead(ID3D11DeviceContext* context, LumaSketch& result) {
        D3D11_MAPPED_SUBRESOURCE map{};
        if (packed_) {
            if (FAILED(context->Map(compact_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map))) return false;
            std::memcpy(result.values.data(), map.pData, result.values.size());
            context->Unmap(compact_.Get(), 0);
            return true;
        }
        if (!staging_ || FAILED(context->Map(staging_.Get(), 0, D3D11_MAP_READ,
                D3D11_MAP_FLAG_DO_NOT_WAIT, &map))) return false;
        result = LumaSketch::Read(static_cast<const uint8_t*>(map.pData), map.RowPitch,
                                  width_, 2*LumaSketch::Rows);
        context->Unmap(staging_.Get(), 0);
        return true;
    }
};
} // namespace mfg
