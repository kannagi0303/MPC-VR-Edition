// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "Helper.h"
#include "DX11VideoProcessor.h"
#include "Utils/Util.h"
#include "Edition/ResourceIds.h"
#include "StartupMarkBytecode.h"
#include "PlaybackBadgesBytecode.h"
#include "BadgeExposureBytecode.h"
#include <memory>
#include <new>

bool CDX11VideoProcessor::CreateMark(MarkResources& destination, bool badges)
{
    // Embedded title artwork, row-major R8 (repeat count, coverage) byte pairs.
    // No font lookup, file access or runtime shader compilation on the first frame.
    const UINT width = badges ? 1024 : 1280, height = badges ? 2816 : 400, pixels = width * height;
    LPVOID raw = nullptr;
    DWORD bytes = 0;
    if (FAILED(GetDataFromResource(raw, bytes, badges ? IDF_EDITION_BADGES : IDF_EDITION_STARTUP_MARK)) || bytes % 2) return false;
    const auto* runs = static_cast<const BYTE*>(raw);
    std::unique_ptr<BYTE[]> image(new (std::nothrow) BYTE[pixels]);
    if (!image) return false;
    UINT used = 0;
    for (DWORD i = 0; i < bytes; i += 2) {
        const UINT count = runs[i];
        if (!count || count > pixels - used) return false;
        memset(image.get() + used, runs[i + 1], count);
        used += count;
    }
    if (used != pixels) return false;

    MarkResources mark;
    CComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 6;
    desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    UINT support = 0;
    if (FAILED(m_pDevice->CheckFormatSupport(desc.Format, &support)) ||
        !(support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)) return false;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    const D3D11_BUFFER_DESC constants{64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    if (FAILED(m_pDevice->CreateTexture2D(&desc, nullptr, &texture)) ||
        FAILED(m_pDevice->CreateShaderResourceView(texture, nullptr, &mark.mask)) ||
        FAILED(m_pDevice->CreatePixelShader(badges ? PlaybackBadgesPS : StartupMarkPS,
            badges ? sizeof(PlaybackBadgesPS) : sizeof(StartupMarkPS), nullptr, &mark.shader)) ||
        FAILED(m_pDevice->CreateBuffer(&constants, nullptr, &mark.constants)) ||
        FAILED(m_pDevice->CreateSamplerState(&sampler, &mark.sampler))) return false;
    m_pDeviceContext->UpdateSubresource(texture, 0, nullptr, image.get(), width, 0);
    m_pDeviceContext->GenerateMips(mark.mask);
    destination = mark;
    return true;
}

LONG CDX11VideoProcessor::DrawStartupMark(ID3D11Texture2D* target, unsigned run, uint64_t now)
{
    // The run advances only when leaving Stopped. Seeks, pause/resume and
    // device recreation must never start another five-second window.
    if (run != m_startupMarkRun) {
        m_startupMarkRun = run;
        m_startupMarkStart = now;
        m_startupMarkDone = false;
    }
    if (m_startupMarkDone) return 0;
    const auto elapsed = now - m_startupMarkStart;
    const bool showLogo = m_osdReplay ? (m_osdReplay & 8u) != 0 : m_showStartupLogo.load(std::memory_order_relaxed);
    if (!showLogo || elapsed >= 5000) {
        m_startupMarkDone = true;
        return 0;
    }
    return DrawMark(target, elapsed, nullptr);
}

void CDX11VideoProcessor::UpdateBadgeExposure(const edition::osd::Page& page, uint64_t elapsed, float peak)
{
    auto& bg = m_badgeBackdrop;
    if (!bg.meter) return;
    const bool reset = bg.corner != page.corner || bg.pageStart != page.start || elapsed < bg.sampleMs;
    if (!reset && elapsed == bg.sampleMs) return; // paused redraw
    const float dt = reset ? 0.f : (std::min)(.1f, float(elapsed-bg.sampleMs)*.001f);
    const float meter[16]{float(page.Count()), peak, dt, reset ? 1.f : 0.f};
    auto& mark = m_badgeMark;
    m_pDeviceContext->UpdateSubresource(mark.constants, 0, nullptr, meter, 0, 0);
    const unsigned next = 1-bg.current;
    ID3D11ShaderResourceView* history = reset ? nullptr : bg.exposureView[bg.current].p;
    m_pDeviceContext->PSSetShaderResources(1,1,&history);
    D3D11_VIEWPORT vp{0,0,meter[0],1,0,1};
    TextureBlt11(m_pDeviceContext, bg.exposureTarget[next], vp, m_pVSimpleInputLayout,
        m_pVS_Simple, bg.meter, bg.view, mark.sampler, mark.constants, m_pVertexBuffer, nullptr);
    m_pDeviceContext->OMSetRenderTargets(0,nullptr,nullptr);
    bg.current = next;
    bg.corner = page.corner;
    bg.pageStart = page.start;
    bg.sampleMs = elapsed;
}

LONG CDX11VideoProcessor::DrawMark(ID3D11Texture2D* target, uint64_t elapsed, const edition::osd::Page* page)
{
    auto& mark = page ? m_badgeMark : m_startupMark;
    if (mark.failed || !m_pAlphaBlendState) return 0;
    D3D11_TEXTURE2D_DESC desc{};
    target->GetDesc(&desc);
    // One 280 x 100 logical slot per glass panel, anchored as a group.
    const UINT slot = (std::min)(desc.Width * 280 / 1636, desc.Height * 280 / 915);
    const UINT width = page ? slot * page->Count() : (std::min)(desc.Width / 6, desc.Height / 3);
    if ((page ? slot : width) < 96) return 0;
    const UINT height = page ? (slot * 100 + 140) / 280 : (width * 5 + 8) / 16;
    const UINT yMargin = page ? slot * 28 / 280 : height * 31 / 100;
    const UINT xMargin = page ? slot * 27 / 280 : width / 8;
    const bool right = page && (page->corner == 2 || page->corner == 4);
    const bool bottom = page && page->corner >= 3;
    const UINT top = bottom ? desc.Height - height - yMargin : yMargin;
    const UINT left = right ? desc.Width - width - xMargin : xMargin;
    if (!mark.mask && !CreateMark(mark, page != nullptr)) {
        mark.failed = true;
        return 0;
    }
    CComPtr<ID3D11RenderTargetView> view;
    if (FAILED(m_pDevice->CreateRenderTargetView(target, nullptr, &view)) ||
        FAILED(FillVertexBuffer(m_pDeviceContext, m_pVertexBuffer, 1, 1, CRect(0,0,1,1), 0, false))) return 0;
    const bool pq = m_currentSwapChainColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    float params[16]{float(elapsed)*.001f, 1280.f/width, pq ? .58f : 1.f, 0};
    if (page) {
        params[1] = 280.f / slot;
        auto pack = [](float* out, const edition::osd::Badge& b) {
            out[0] = float(b.kind);
            out[1] = b.audioMode ? float(b.audioMode) : float(b.target ? b.sourceFps : Resolution(b.input));
            out[2] = float(Resolution(b.output));
            out[3] = float(b.target);
        };
        pack(params+4, page->first);
        pack(params+8, page->second);
        pack(params+12, page->third);
        // A negative count selects plain tinted glass if the backbuffer
        // cannot be sampled. Cache failures until the size/format changes.
        params[3] = -float(page->Count());
        if (desc.SampleDesc.Count == 1) {
            auto& bg = m_badgeBackdrop;
            if (bg.width != width || bg.height != height || bg.format != desc.Format) {
                bg = {};
                bg.width = width;
                bg.height = height;
                bg.format = desc.Format;
                D3D11_TEXTURE2D_DESC region{};
                region.Width = width;
                region.Height = height;
                region.Format = desc.Format;
                region.MipLevels = region.ArraySize = region.SampleDesc.Count = 1;
                region.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (SUCCEEDED(m_pDevice->CreateTexture2D(&region, nullptr, &bg.texture)) &&
                    FAILED(m_pDevice->CreateShaderResourceView(bg.texture, nullptr, &bg.view)))
                    bg.texture.Release();
                // Keep adaptation optional. No staging resources or CPU readback.
                region.Width = 3;
                region.Height = 1;
                region.Format = DXGI_FORMAT_R16_FLOAT;
                region.BindFlags |= D3D11_BIND_RENDER_TARGET;
                for (unsigned i=0; bg.view && i<2; ++i) {
                    CComPtr<ID3D11Texture2D> strip;
                    if (FAILED(m_pDevice->CreateTexture2D(&region,nullptr,&strip)) ||
                        FAILED(m_pDevice->CreateRenderTargetView(strip,nullptr,&bg.exposureTarget[i])) ||
                        FAILED(m_pDevice->CreateShaderResourceView(strip,nullptr,&bg.exposureView[i]))) break;
                }
                if (bg.exposureView[1])
                    m_pDevice->CreatePixelShader(BadgeExposurePS,sizeof(BadgeExposurePS),nullptr,&bg.meter);
            }
            if (bg.view) {
                const D3D11_BOX box{left,top,0,left+width,top+height,1};
                m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
                m_pDeviceContext->CopySubresourceRegion(bg.texture,0,0,0,0,target,0,&box);
                m_pDeviceContext->RSSetState(nullptr);
                UpdateBadgeExposure(*page,elapsed,params[2]);
                ID3D11ShaderResourceView* snapshot[]{bg.view, bg.meter ? bg.exposureView[bg.current].p : nullptr};
                m_pDeviceContext->PSSetShaderResources(1,2,snapshot);
                params[3] = float(page->Count());
            }
        }
    }
    m_pDeviceContext->UpdateSubresource(mark.constants, 0, nullptr, params, 0, 0);
    D3D11_VIEWPORT viewport{float(left), float(top), float(width), float(height), 0, 1};
    m_pDeviceContext->RSSetState(nullptr);
    TextureBlt11(m_pDeviceContext, view, viewport, m_pVSimpleInputLayout, m_pVS_Simple,
        mark.shader, mark.mask, mark.sampler, mark.constants,
        m_pVertexBuffer, m_pAlphaBlendState);
    m_pDeviceContext->OMSetBlendState(nullptr, nullptr, D3D11_DEFAULT_SAMPLE_MASK);
    m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    if (page && params[3] > 0) {
        ID3D11ShaderResourceView* empty[2]{};
        m_pDeviceContext->PSSetShaderResources(1,2,empty);
    }
    if (page) m_statusDraws.badges = true;
    else m_statusDraws.logo = true;
    // Statistics are anchored at the top. Never push them below a bottom badge.
    return bottom ? 0 : LONG(top + height);
}
