// SPDX-License-Identifier: GPL-3.0-or-later
// Included by DX11VideoProcessorSvdLut.cpp. The producer owns the short-lived
// depth ring and mask ping-pong. Keep only small, immutable GPU snapshots.
void CDX11VideoProcessor::CaptureSceneDepth(SceneFrame& frame, const Tex2D_t& source,
    const CRect& visible, REFERENCE_TIME pts)
{
    frame.depth.reset();
    frame.farMask.reset();
    if (pts < 0 || (!UsesDepthSr() && !UsesDepthMfg()) || !PerceptualEnabled() ||
        visible != CRect(0, 0, source.desc.Width, source.desc.Height) || CanProjectJvr()) return;
    const auto size = ProcessingSourceRect(false).Size();
    if (!m_depth.MatchesColorPicture(visible.Width(), visible.Height()) &&
        !(MfgDepthSourceEligible() && m_renderRect == m_videoRect && m_depth.MatchesColorSource(size.cx, size.cy)))
        return;
    const auto estimate = m_depth.ForFrame(pts);
    if (!estimate.view) {
        ResetFarDimmingField();
        return;
    }
    const auto snapshot = [&](ID3D11ShaderResourceView* input, std::shared_ptr<SceneSnapshot>& output) {
        CComPtr<ID3D11Resource> resource;
        input->GetResource(&resource);
        CComQIPtr<ID3D11Texture2D> texture(resource);
        if (!texture) return;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        auto& pool = m_sceneAnalysis.snapshots;
        for (auto& slot : pool) {
            if (slot.use_count() == 1 && slot->desc.Format == desc.Format &&
                slot->desc.Width == desc.Width && slot->desc.Height == desc.Height &&
                slot->desc.ArraySize == desc.ArraySize && slot->desc.MipLevels == desc.MipLevels &&
                slot->desc.SampleDesc.Count == desc.SampleDesc.Count &&
                slot->desc.SampleDesc.Quality == desc.SampleDesc.Quality) {
                output = slot;
                break;
            }
        }
        if (!output) {
            auto fresh = std::make_shared<SceneSnapshot>();
            fresh->desc = desc;
            if (FAILED(m_pDevice->CreateTexture2D(&desc, nullptr, &fresh->texture)) ||
                FAILED(m_pDevice->CreateShaderResourceView(fresh->texture, nullptr, &fresh->view))) return;
            if (pool.size() < 128) pool.push_back(fresh);
            output = std::move(fresh);
        }
        output->lastCaptureTick = GetTickCount64();
        m_pDeviceContext->CopyResource(output->texture, texture);
    };
    snapshot(estimate.view, frame.depth);
    if (!frame.depth) return;
    frame.rotated = estimate.rotated;
    if (m_pFilter->m_videoEnhancement.load() > 0) {
        // PrepareFarDimmingField uses the same sampler as the output shader.
        if (!m_perceptual.sampler) PreparePerceptualShader(0);
        if (m_perceptual.sampler) {
            if (auto* mask = PrepareFarDimmingField(source, visible, pts, estimate)) {
                snapshot(mask, frame.farMask);
                return;
            }
        }
    }
    ResetFarDimmingField();
}

HRESULT CDX11VideoProcessor::DrawSceneGrade(const CompletedFrame& frame, ID3D11Texture2D* target,
    const CRect& picture, bool geometryChanging)
{
    const auto& scene = frame.sceneFrame;
    if (!scene || !scene->grade || !target || !frame.image.pShaderResource ||
        m_currentSwapChainColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
        SourceIsHDR() || m_bVPUseRTXVideoHDR || m_pPSHalfOUtoInterlace) return S_FALSE;
    const auto& grade = *scene->grade;
    const float blend = m_pFilter->m_videoEnhancement.load() / 100.f;
    const bool useLut = grade.lut && blend > 0.f && PreparePerceptualShader(2) == S_OK;
    const bool perceptual = useLut || (PerceptualEnabled() && PreparePerceptualShader(0) == S_OK);
    if (!perceptual && !(grade.active && AdaptiveToneSupported())) return S_FALSE;
    D3D11_TEXTURE2D_DESC d{};
    target->GetDesc(&d);
    const CRect area(0, 0, d.Width, d.Height);
    CRect visible;
    if (!SupportedSdrFormat(d.Format) || !visible.IntersectRect(picture, area) ||
        visible.Width() < 2 || visible.Height() < 2) return S_FALSE;

    const auto& input = frame.image.desc;
    const Tex2D_t* source = &frame.image;
    const CRect inputBounds(0, 0, input.Width, input.Height);
    const bool translated = frame.videoOnly && !frame.projected && !geometryChanging &&
        frame.picture == inputBounds && picture == visible && picture != area &&
        picture.Size() == inputBounds.Size() && input.Format == d.Format &&
        input.SampleDesc.Count == 1 && d.SampleDesc.Count == 1;
    if (translated) {
        // Keep output coordinates for dithering. Only the source load moves.
        CComPtr<ID3D11RenderTargetView> view;
        if (FAILED(m_pDevice->CreateRenderTargetView(target, nullptr, &view))) return S_FALSE;
        const float black[4] = {0, 0, 0, 1};
        m_pDeviceContext->ClearRenderTargetView(view, black);
    } else if (frame.picture != picture || input.Width != d.Width || input.Height != d.Height) {
        // The fused shader loads pixels at destination coordinates. Resize or
        // letterbox once, using the existing scratch, only when geometry differs.
        if (FAILED(EnsureSvdLutPicture(d.Format, d.Width, d.Height))) return S_FALSE;
        if (DrawCompletedVideo(frame, m_svdLut.picture.pTexture, picture, geometryChanging, &area) != S_OK)
            return S_FALSE;
        source = &m_svdLut.picture;
    }
    const bool depthAligned = !frame.projected && picture == visible && !geometryChanging;
    // Borrow only the draw fields. The producer's observation history, pending
    // readback and eligibility never advance on presentation or a paused redraw.
    auto& a = m_adaptiveTone;
    struct Restore {
        decltype(a) state;
        edition::adaptive_tone::Curve curve;
        int64_t locked, activation;
        bool active, allow;
        ~Restore() {
            state.shot.curve = curve;
            state.shot.locked = locked;
            state.shot.activation = activation;
            state.shot.active = active;
            state.allowDraw = allow;
            state.uploadedPts = INVALID_TIME;
        }
    } restore{a, a.shot.curve, a.shot.locked, a.shot.activation, a.shot.active, a.allowDraw};
    a.applied = false;
    a.shot.curve = grade.curve;
    a.shot.active = grade.active;
    a.shot.locked = a.shot.activation = frame.pts;
    a.uploadedPts = INVALID_TIME;
    a.allowDraw = grade.active;
    const CRect& dst = translated ? picture : area;
    const CRect& src = translated ? inputBounds : area;
    if (!perceptual) return DrawAdaptiveTone(*source, target, src, dst, frame.pts, &visible);
    const CPoint offset(src.left - dst.left, src.top - dst.top);
    const auto hr = ApplyPerceptual(*source, target, dst, visible, offset, frame.pts,
        useLut ? 2 : 0, grade.lut, grade.tone, useLut, blend, depthAligned, scene.get());
    m_svdLutRawTest.active = useLut && hr == S_OK;
    if (blend > 0 && hr == S_OK && vrstartup::Pending(vrstartup::FirstSceneLut) &&
        vrstartup::Pending(vrstartup::FirstSceneWithoutLut))
        vrstartup::Mark(useLut ? vrstartup::FirstSceneLut : vrstartup::FirstSceneWithoutLut);
    if (m_svdLutRawTest.active && m_svdLutRawTest.activationPts == INVALID_TIME)
        m_svdLutRawTest.activationPts = frame.pts;
    return hr;
}
