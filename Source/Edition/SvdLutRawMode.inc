// SPDX-License-Identifier: GPL-3.0-or-later
// Video Enhancement production temporal SVDLUT path (former B).
// User-controlled calibrated output strength; historical shader identifiers retained for traceability.

void CDX11VideoProcessor::ReleaseSvdLutRawTest(bool fast)
{
    auto& b = m_svdLutRawTest;
    b.model.Stop(fast || m_fastShutdown);
    b.frames = {};
    for (auto& capture : b.captures) {
        capture.pending = false;
        capture.input.reset();
        capture.staging.Release();
        capture.retained.Release();
        capture.compact.Release();
    }
    b.inFlight = false;
    b.inFlightPts = INVALID_TIME;
    b.inFlightFence = 0;
    b.frameSlot = b.captureSlot = 0;
    b.heldView.Reset();
    b.heldParameters.reset();
    b.b2CachedView.Reset();
    b.b2CachedSourcePts = INVALID_TIME;
    b.b2CachedRefinedReady = false;
    b.b2CachedTone = b.b2LastTone = svdlut::b2::luma::NoLuma;
    b.b2ShotPts = INVALID_TIME;
    b.b2ShotValid = false;
    b.b2ShotSignature = {};
    b.b2DrawRecords = {};
    b.b2DrawSlot = 0;
    b.b2Presented = {};
    b.b2Analyses = 0;
    b.b2AnalysisTicks = b.b2BudgetSkips = 0;
    b.b2ShaderAttempted = b.b2ShaderFailed = false;
    b.b2MemoryShaderAttempted = b.b2MemoryShaderFailed = false;
    b.heldPts = INVALID_TIME;
    b.heldFence = 0;
    b.sourceTimeline = {};
    b.heldInputPts = {INVALID_TIME, INVALID_TIME};
    b.heldContributions = {};
    b.heldSignatureReady = false;
    b.activationPts = INVALID_TIME;
    b.sourceLutChecks = b.sourceLutExactReady = 0;
    b.sourceLutDraws = b.sourceLutFutureDraws = 0;
    b.sourceLutFutureShareSum = 0.0;
    b.skippedCapture = 0;
    b.completed = 0;
    b.attempted = b.failed = b.active = false;
    b.srFallback = false;
    b.thumbnail.Release();
    b.evidence.Release();
    b.picture.Release();
    b.sampler.Release();
    b.constants.Release();
    b.b2LuminanceShader.Release();
    b.b2MemoryShader.Release();
}

// [VE-01 | 2026-11-24 16:39:20 +08:00] SVDLUT model initialization (reference graph).
bool CDX11VideoProcessor::StartSvdLutRawTest()
{
    auto& b = m_svdLutRawTest;
    b.attempted = true;
    CComQIPtr<IDXGIDevice> dxgi(m_pDevice.p);
    CComPtr<IDXGIAdapter> adapter;
    b.failed = !dxgi || FAILED(dxgi->GetAdapter(&adapter)) ||
        !b.model.Start(adapter, m_pDevice, NgxRuntime::EditionDir(), true);
    return !b.failed;
}

// Called after Process, before adding the SR-only startup flag. The model
// worker owns its D3D12 queue. No image, dispatch or wait on this path.
void CDX11VideoProcessor::PrimeSvdLutForSr()
{
    auto& b = m_svdLutRawTest;
    if (b.attempted || !m_startupPresented || m_dlssSRAfterMfg || m_fastShutdown ||
        !m_pFilter->m_videoEnhancement.load() || m_pFilter->m_filterState != State_Running ||
        m_pFilter->m_Stepping || m_pFilter->m_bClockStalled || m_resizePending ||
        m_completedPresentFairness.Active() || !SourceToneEligible() ||
        !VideoEnhancementMayStart(m_completingSample)) return;
    b.srFallback = StartSvdLutRawTest();
}

void CDX11VideoProcessor::FinishSvdLutSrPrime()
{
    if (!m_svdLutRawTest.srFallback) return;
    // The fallback can have used scaled VP pixels. Resolve queued originals
    // with their own scene references before discarding the old analysis
    // domain. Keep the initialized worker, presentation queue and deadlines.
    if (!m_sceneAnalysis.pending.empty()) AdvanceSceneAnalysis(LLONG_MAX);
    ResetSvdLutHistory();
}

HRESULT CDX11VideoProcessor::PrepareSvdLutRawResources()
{
    auto& b = m_svdLutRawTest;
    HRESULT hr = b.thumbnail.CheckCreate(m_pDevice, ThumbFormat,
        ThumbSize, ThumbSize, Tex2D_DefaultShaderRTarget);
    if (FAILED(hr)) return hr;
    if (!b.constants) {
        D3D11_BUFFER_DESC cb{};
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        // Keep the validated B2 shader constant-buffer layout.
        cb.ByteWidth = 16 * sizeof(float);
        hr = m_pDevice->CreateBuffer(&cb, nullptr, &b.constants);
        if (FAILED(hr)) return hr;
    }
    if (!b.sampler) {
        D3D11_SAMPLER_DESC desc{};
        desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        desc.MaxAnisotropy = 1;
        desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        hr = m_pDevice->CreateSamplerState(&desc, &b.sampler);
        if (FAILED(hr)) return hr;
    }
    // Shader preparation belongs to ModelWorker, never RendererLock.
    const auto* prepared = b.model.PreparedShaders();
    if (!prepared || !prepared->thumbnail) return E_FAIL;
    if (!b.b2ShaderAttempted) {
        b.b2ShaderAttempted = true;
        b.b2LuminanceShader = prepared->luma.Get();
        b.b2ShaderFailed = !b.b2LuminanceShader;
    }
    if (!b.b2MemoryShaderAttempted) {
        b.b2MemoryShaderAttempted = true;
        b.b2MemoryShader = prepared->chroma.Get();
        b.b2MemoryShaderFailed = !b.b2MemoryShader;
    }
    if (!prepared->fused && !b.b2MemoryShader && !b.b2LuminanceShader) return E_FAIL;
    return S_OK;
}

HRESULT CDX11VideoProcessor::EnsureSvdLutRawPicture(DXGI_FORMAT format, UINT width, UINT height)
{
    auto& target = m_svdLutRawTest.picture;
    const bool same = target.pTexture && target.desc.Format == format;
    if (same && target.desc.Width >= width && target.desc.Height >= height) return S_OK;
    const auto& screen = m_pFilter->m_DisplayConfig;
    const UINT w = (std::max)({width, UINT(screen.width), same ? target.desc.Width : 0u});
    const UINT h = (std::max)({height, UINT(screen.height), same ? target.desc.Height : 0u});
    Tex2D_t replacement;
    HRESULT hr = replacement.Create(m_pDevice, format, w, h, Tex2D_DefaultShaderRTarget);
    if (FAILED(hr) && (w != width || h != height))
        hr = replacement.Create(m_pDevice, format, width, height, Tex2D_DefaultShaderRTarget);
    if (SUCCEEDED(hr)) target = std::move(replacement);
    return hr;
}

// Nonblocking Temporal B only. The screenshot is reduced to 256x256 on the
// immediate D3D11 context, copied into a small STAGING RING, then polled with
// DO_NOT_WAIT. Never map, wait for a model, or upload a view while presenting
// an original frame unless the data is already ready.
void CDX11VideoProcessor::ResetSvdLutTemporalQueue()
{
    ClearEarlyOriginal();
    DiscardEarlyAdaptiveTone(m_futureOriginal.pts,m_futureOriginal.epoch);
    m_futureOriginal = {}; // whole analysis timeline is invalidated below
    auto& b = m_svdLutRawTest;
    b.model.Invalidate();
    for (auto& capture : b.captures) {
        capture.pending = false;
        capture.input.reset();
        capture.pts = INVALID_TIME;
        capture.fence = 0;
    }
    b.inFlight = false;
    b.inFlightPts = INVALID_TIME;
    b.inFlightFence = 0;
    b.captureSlot = b.frameSlot = 0;
    b.frames = {};
    b.heldView.Reset();
    b.heldParameters.reset();
    b.b2CachedView.Reset();
    b.b2CachedSourcePts = INVALID_TIME;
    b.b2CachedRefinedReady = false;
    b.b2CachedTone = b.b2LastTone = svdlut::b2::luma::NoLuma;
    b.b2ShotPts = INVALID_TIME;
    b.b2ShotValid = false;
    b.b2ShotSignature = {};
    b.b2DrawRecords = {};
    b.b2DrawSlot = 0;
    b.b2Presented = {};
    b.heldPts = INVALID_TIME;
    b.heldFence = 0;
    b.sourceTimeline = {};
    b.heldInputPts = {INVALID_TIME, INVALID_TIME};
    b.heldContributions = {};
    b.heldSignatureReady = false;
    b.activationPts = INVALID_TIME;
}

void CDX11VideoProcessor::PollSvdLutTemporalQueue()
{
    auto& b = m_svdLutRawTest;
    if (b.model.GetState() == svdlut::ModelWorker::State::Failed) {
        b.failed = true;
        return;
    }
    if (b.inFlight) {
        auto result = b.model.TryTakeFrameResult();
        if (result.view && result.parameters) {
            auto entry = std::find_if(b.frames.begin(), b.frames.end(), [&](const auto& frame) {
                return frame.pts == b.inFlightPts && frame.fence == b.inFlightFence;
            });
            svdlut::temporal::Features features{};
            constexpr size_t Values = sizeof(svdlut::Parameters::lut) / sizeof(float);
            const auto packed = std::span<const float>(&result.parameters->lut[0][0], Values);
            const bool valid = CPUInfo::HaveAVX2()
                ? svdlut::temporal::BuildColorFeaturesAvx2(packed, features)
                : svdlut::temporal::BuildColorFeatures(packed, features);
            if (valid) {
                // Preserve a completed result even if the corresponding frame
                // was evicted while the GPU worker was running.
                if (b.heldPts == INVALID_TIME || b.inFlightPts >= b.heldPts) {
                    b.heldView = result.view;
                    b.heldParameters = result.parameters;
                    b.heldPts = b.inFlightPts;
                    b.heldFence = b.inFlightFence;
                    b.heldInputPts = {b.inFlightPts, b.inFlightPts};
                    b.heldContributions = {};
                    b.heldSignature = b.inFlightSignature;
                    b.heldSignatureReady = true;
                }
                if (entry != b.frames.end()) {
                    entry->view = std::move(result.view);
                    entry->parameters = std::move(result.parameters);
                    entry->colorFeatures = features;
                }
                ++b.completed;
            }
            b.inFlight = false;
        }
    }
    // GPU readback is independent of inference. In the previous pipeline
    // thumbnails were not mapped at all while DirectML was busy, so even a
    // completed original-frame signature was marked unknown. The present path
    // then alternated between an ungraded frame and a graded one. Always
    // harvest ready ORIGINAL thumbnails first (DO_NOT_WAIT), with no extra
    // inference or full-resolution passes.
    const bool canSelect = !b.inFlight && b.model.ReadyForInput();
    for (auto& capture : b.captures) {
        if (!capture.pending) continue;
        D3D11_MAPPED_SUBRESOURCE map{};
        auto& readback = capture.sparse ? capture.compact : capture.staging;
        const HRESULT hr = m_pDeviceContext->Map(readback.pTexture, 0,
            D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
        capture.pending = false;
        if (FAILED(hr)) {
            capture.input.reset();
            capture.pts = INVALID_TIME;
            ++b.skippedCapture;
            continue;
        }
        const auto frame = std::find_if(b.frames.begin(), b.frames.end(), [&](const auto& f) {
            return f.pts == capture.pts && f.fence == capture.fence;
        });
        if (capture.sparse) {
            const auto* data = static_cast<const uint8_t*>(map.pData);
            if (frame != b.frames.end()) {
                frame->signature = svdlut::input::ReadSignatureWith([&](unsigned x, unsigned y, unsigned c) {
                    return svdlut::input::Code(data, map.RowPitch, x/4, y/4, c);
                });
                frame->b2Samples = svdlut::b2::refined::ReadSamplesWith([&](unsigned x, unsigned y, unsigned c) {
                    const unsigned i = (y/16 * 16 + x/16)*2 + (x%16 == 12);
                    return svdlut::input::Code(data, map.RowPitch, i%64, 64+i/64, c);
                });
                frame->signatureReady = frame->b2SamplesReady = true;
            }
            m_pDeviceContext->Unmap(readback.pTexture, 0);
            capture.sparse = false;
            if (frame != b.frames.end() && SceneNeedsLut(capture.pts, frame->signature)) {
                // An unexpected cut needs the exact retained original. Never block Map.
                m_pDeviceContext->CopyResource(capture.staging.pTexture, capture.retained.pTexture);
                capture.pending = capture.recovering = true;
            } else {
                capture.pts = INVALID_TIME;
            }
            continue;
        }
        bool evidenceOnly = false;
        if (frame != b.frames.end()) {
            const auto* pixels = static_cast<const uint8_t*>(map.pData);
            // Decide inside the existing Map only when this poll can select
            // candidates. A busy worker may see a different shot at selection
            // time, so retain the full CPU input for every deferred candidate.
            const bool checkShot = canSelect && !capture.fence && m_sceneAnalysis.staging;
            if (checkShot) {
                frame->signature = ReadSignature(pixels, map.RowPitch);
                evidenceOnly = !SceneNeedsLut(capture.pts, frame->signature);
            }
            if (!evidenceOnly) capture.input = ReadSvdLutImage(pixels, map.RowPitch);
            if (checkShot || !capture.input) {
                // Preserve sparse evidence even if model input allocation failed.
                if (!checkShot) frame->signature = ReadSignature(pixels, map.RowPitch);
                frame->b2Samples = svdlut::b2::refined::ReadSamples(pixels, map.RowPitch);
            } else {
                const auto read = [&](unsigned x, unsigned y, unsigned c) {
                    return svdlut::input::PlanarCode(*capture.input, x, y, c);
                };
                frame->signature = svdlut::input::ReadSignatureWith(read);
                frame->b2Samples = svdlut::b2::refined::ReadSamplesWith(read);
            }
            frame->signatureReady = true;
            frame->b2SamplesReady = true;
        }
        m_pDeviceContext->Unmap(capture.staging.pTexture, 0);
        if (frame == b.frames.end() || !capture.input) {
            capture.input.reset();
            capture.pts = INVALID_TIME;
            if (!evidenceOnly) ++b.skippedCapture;
        }
    }

    if (!canSelect && (b.inFlight || !b.model.ReadyForInput())) return;
    // Submit the oldest ready ORIGINAL thumbnail. Up to three CPU thumbnails
    // can wait while the one worker is busy; never dispatch a generated frame.
    SvdLutTemporalCapture* oldest = nullptr;
    for (auto& capture : b.captures) {
        if (!capture.input) continue;
        const auto frame = std::find_if(b.frames.begin(), b.frames.end(), [&](const auto& f) {
            return f.pts == capture.pts && f.fence == capture.fence;
        });
        if (frame == b.frames.end()) {
            capture.input.reset();
            capture.pts = INVALID_TIME;
            ++b.skippedCapture;
            continue;
        }
        // Preserve every thumbnail signature for cuts. Only representative
        // originals need a full inference once a buffered shot has evidence.
        if (!capture.fence && frame->signatureReady && !SceneNeedsLut(capture.pts, frame->signature)) {
            capture.input.reset();
            capture.pts = INVALID_TIME;
            continue;
        }
        if (!oldest || capture.pts < oldest->pts) oldest = &capture;
    }
    if (!oldest) return;
    for (const auto& capture : b.captures)
        if (capture.pending && capture.recovering && capture.pts < oldest->pts) return;
    if (b.activationPts == INVALID_TIME && !VideoEnhancementMayStart(oldest->fence != 0)) return;
    const auto frame = std::find_if(b.frames.begin(), b.frames.end(), [&](const auto& f) {
        return f.pts == oldest->pts && f.fence == oldest->fence;
    });
    if (frame == b.frames.end()) return;
    const auto pts = oldest->pts;
    const auto fence = oldest->fence;
    const auto signature = frame->signature;
    if (!b.model.Submit(std::move(oldest->input))) {
        ++b.skippedCapture;
        oldest->input.reset();
        oldest->pts = INVALID_TIME;
        return;
    }
    oldest->pts = INVALID_TIME;
    b.inFlight = true;
    b.inFlightPts = pts;
    b.inFlightFence = fence;
    b.inFlightSignature = signature;
}

CDX11VideoProcessor::SvdLutRawFrame* CDX11VideoProcessor::QueueSvdLutTemporalFrame(
    const Tex2D_t& source, const CRect& sample, REFERENCE_TIME pts, uint64_t fence)
{
    auto& b = m_svdLutRawTest;
    if (pts == INVALID_TIME) return nullptr;
    // A redraw, retry, or future prefetch must never cause a second inference.
    for (auto& entry : b.frames)
        if (entry.pts == pts && entry.fence == fence) return &entry;
    if (b.activationPts == INVALID_TIME && !VideoEnhancementMayStart(fence != 0)) return nullptr;
    // Admission control protects the Completed Video Buffer. Under pressure,
    // skip optional *LUT inference*, never a decoded/original video frame.
    // Allow an idle worker to recover even if the buffer remains shallow.
    if (b.completed && m_completingSample &&
        (b.inFlight || std::any_of(b.captures.begin(), b.captures.end(),
            [](const auto& c) { return c.pending || bool(c.input); }))) {
        CRefTime stream;
        if (SUCCEEDED(m_pFilter->StreamTime(stream)) &&
            GetCompletedBufferTime(stream).ready < 80 * 10000) {
            ++b.skippedCapture;
            return nullptr;
        }
    }
    SvdLutTemporalCapture* slot = nullptr;
    for (size_t i = 0; i < b.captures.size(); ++i) {
        auto& candidate = b.captures[(b.captureSlot + i) % b.captures.size()];
        if (!candidate.pending && !candidate.input) { slot = &candidate; b.captureSlot = (b.captureSlot + i + 1) % b.captures.size(); break; }
    }
    if (!slot) {
        // Playback is deadline-ordered: preserve the oldest (nearest-to-
        // presentation) outstanding thumbnail. Evict only a LATER pending
        // thumbnail if an earlier source frame arrives out of order.
        // Previous code evicted the oldest every time the small ring filled,
        // repeatedly starving the startup/seek queue head of its signature.
        auto* farthest = &*std::max_element(b.captures.begin(), b.captures.end(),
            [](const auto& x, const auto& y) { return x.pts < y.pts; });
        if (pts >= farthest->pts) {
            ++b.skippedCapture;
            return nullptr;
        }
        slot = farthest;
        for (auto& old : b.frames) {
            if (old.pts == slot->pts && old.fence == slot->fence && !old.view) {
                old = {};
                break;
            }
        }
        slot->pending = false;
        slot->input.reset();
        slot->pts = INVALID_TIME;
        ++b.skippedCapture;
    }
    if (FAILED(slot->staging.CheckCreate(m_pDevice, ThumbFormat,
            ThumbSize, ThumbSize, Tex2D_StagingRead))) { ++b.skippedCapture; return nullptr; }
    m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    // Only speculate in a locked scene. Keep a complete thumbnail per pending
    // slot until the new signature confirms that this is still the same shot.
    const auto& s = m_sceneAnalysis;
    const auto* shaders = b.model.PreparedShaders();
    const bool compact = !fence && s.current && s.current->samples.Locked() &&
        !SceneNeedsLut(pts, s.previous) && shaders && shaders->evidence &&
        SUCCEEDED(b.evidence.CheckCreate(m_pDevice, ThumbFormat, 64, 72, Tex2D_DefaultShaderRTarget)) &&
        SUCCEEDED(slot->compact.CheckCreate(m_pDevice, ThumbFormat, 64, 72, Tex2D_StagingRead)) &&
        SUCCEEDED(slot->retained.CheckCreate(m_pDevice, ThumbFormat, ThumbSize, ThumbSize, Tex2D_DefaultShaderRTarget));
    auto& thumbnail = compact ? slot->retained : b.thumbnail;
    const HRESULT hr = RenderSvdLutThumbnail(source, thumbnail.pTexture, sample);
    m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    if (FAILED(hr)) { ++b.skippedCapture; return nullptr; }
    slot->recovering = false;
    slot->sparse = compact && SUCCEEDED(TextureCopyRect(thumbnail, b.evidence.pTexture,
        CRect(0,0,ThumbSize,ThumbSize), CRect(0,0,64,72), shaders->evidence.Get(), nullptr, 0, false));
    if (slot->sparse) {
        m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* empty = nullptr;
        m_pDeviceContext->PSSetShaderResources(0, 1, &empty);
        m_pDeviceContext->CopyResource(slot->compact.pTexture, b.evidence.pTexture);
    } else {
        m_pDeviceContext->CopyResource(slot->staging.pTexture, thumbnail.pTexture);
    }
    slot->pts = pts;
    slot->fence = fence;
    slot->input.reset();
    slot->pending = true;
    auto& entry = b.frames[b.frameSlot];
    b.frameSlot = (b.frameSlot + 1) % b.frames.size();
    entry = {};
    entry.pts = pts;
    entry.fence = fence;
    return &entry;
}

namespace {
// The only scene evidence used by Temporal B comes from decoded/original
// completed-frame thumbnails. Never inspect MFG-generated frames. A missing
// signature for a queued original means "unknown", NOT "same scene".
template <typename Frames>
const auto* TemporalReferenceFrame(const Frames& frames, REFERENCE_TIME pts, uint64_t fence)
{
    using Frame = typename Frames::value_type;
    const Frame* exact = nullptr;
    const Frame* preceding = nullptr;
    const Frame* following = nullptr;
    const Frame* newestOriginal = nullptr;
    for (const auto& frame : frames) {
        if (frame.pts == INVALID_TIME) continue;
        if (frame.pts == pts && (fence == 0 || frame.fence == fence)) exact = &frame;
        if (frame.pts <= pts && (!newestOriginal || newestOriginal->pts < frame.pts))
            newestOriginal = &frame;
        if (frame.pts <= pts && frame.signatureReady &&
            (!preceding || preceding->pts < frame.pts)) preceding = &frame;
        if (frame.pts > pts && frame.signatureReady &&
            (!following || following->pts > frame.pts)) following = &frame;
    }
    if (exact) return exact->signatureReady ? exact : nullptr;
    if (newestOriginal && !newestOriginal->signatureReady) return static_cast<const Frame*>(nullptr);
    // A generated frame belongs between ORIGINALs. Prefer the original
    // before its timestamp, and only borrow the next one's signature when
    // no earlier original was captured near this timestamp.
    if (preceding && pts - preceding->pts <= 80 * 10000) return preceding;
    if (following && following->pts - pts <= 50 * 10000) return following;
    return static_cast<const Frame*>(nullptr);
}

// Original producer captures are keyed by the real corrected source PTS
// and its capture namespace. A nearby cached presentation is not evidence
// of the preceding original. Reuse the existing temporal window only as
// the mathematical support bound, not a fixed source-FPS guess.
template <typename Frames, typename Depth>
const auto* SourceOriginalReference(const Frames& frames, REFERENCE_TIME pts,
    REFERENCE_TIME previous, uint64_t fence, const Depth& depth)
{
    using Frame = typename Frames::value_type;
    if (pts < 0) return static_cast<const Frame*>(nullptr);
    const Frame* prior = nullptr;
    const bool priorValid = previous >= 0 && previous < pts &&
        pts - previous <= svdlut::temporal::MaximumDistancePts &&
        depth.SameColorScene(previous, pts);
    for (const auto& frame : frames) {
        if (frame.fence != fence || !frame.signatureReady) continue;
        if (frame.pts == pts) return &frame;
        if (priorValid && frame.pts == previous) prior = &frame;
    }
    return prior;
}

template <typename Frames>
const auto* ExactOriginalReference(const Frames& frames, REFERENCE_TIME pts, uint64_t fence)
{
    using Frame = typename Frames::value_type;
    if (pts < 0) return static_cast<const Frame*>(nullptr);
    for (const auto& frame : frames)
        if (frame.pts == pts && frame.fence == fence && frame.signatureReady) return &frame;
    return static_cast<const Frame*>(nullptr);
}

template <typename Frames>
bool TemporalSceneCompatible(const Frames& frames, REFERENCE_TIME fromPts, const float* fromSignature,
    REFERENCE_TIME toPts, const float* toSignature)
{
    std::array<svdlut::temporal::SceneProbe, 16> probes{};
    size_t count = 0;
    for (const auto& frame : frames) {
        if (frame.signatureReady && frame.pts != INVALID_TIME)
            probes[count++] = {frame.signature.data(), frame.pts};
    }
    return svdlut::temporal::SameOriginalScene(std::span(probes.data(), count),
        {fromSignature, fromPts}, {toSignature, toPts});
}
// A temporal transform can contain a raw LUT from another frame, including
// one inherited through several finalized fallback views. Validate the input
// span against newly published cut evidence, not just the cache entry's PTS.
// The legacy presentation path retains its original RGB-only policy.
template <typename Depth>
bool TemporalDepthSpanAllows(const Depth& depth, REFERENCE_TIME originalPts,
    const std::array<REFERENCE_TIME, 2>& span)
{
    if (originalPts == INVALID_TIME) return true;
    return span[0] >= 0 && span[1] >= span[0] &&
        depth.SameColorScene(span[0], originalPts) &&
        depth.SameColorScene(span[1], originalPts);
}
} // namespace

ID3D11ShaderResourceView* CDX11VideoProcessor::SvdLutTemporalReadyView(REFERENCE_TIME pts, uint64_t fence,
    REFERENCE_TIME originalPts)
{
    auto& b = m_svdLutRawTest;
    SvdLutRawFrame* current = nullptr;
    for (auto& frame : b.frames)
        if (frame.pts == pts && frame.fence == fence) { current = &frame; break; }

    // The current original's readback may still be pending. NEVER substitute
    // the previous shot's color grading before inspecting its thumbnail.
    const auto* reference = originalPts == INVALID_TIME ?
        TemporalReferenceFrame(b.frames, pts, fence) :
        ExactOriginalReference(b.frames, pts, fence);
    // The producer may have redirected pts to a recent inspected original.
    // That reference is not permission to reuse a LUT from before a known
    // depth scene cut at the actual original PTS. Unknown scene evidence
    // remains permissive, as in FIX07; never poll or wait here.
    // Legacy presentation (originalPts == INVALID_TIME) is unchanged.
    const auto sourceSceneAllows = [&](REFERENCE_TIME candidatePts) {
        return originalPts == INVALID_TIME ||
            (candidatePts <= originalPts && m_depth.SameColorScene(candidatePts, originalPts));
    };
    const auto compatible = [&](REFERENCE_TIME otherPts, const float* otherSignature) {
        return sourceSceneAllows(otherPts) && reference && reference->signatureReady && otherSignature &&
            sourceSceneAllows(reference->pts) &&
            TemporalSceneCompatible(b.frames, otherPts, otherSignature,
                reference->pts, reference->signature.data());
    };
    const auto remember = [&](SvdLutRawFrame& frame) -> ID3D11ShaderResourceView* {
        auto* view = SvdLutRawViewForFrame(frame, originalPts);
        if (view && frame.signatureReady && (b.heldPts == INVALID_TIME || frame.pts >= b.heldPts)) {
            b.heldView = view;
            b.heldParameters = frame.temporalView && view == frame.temporalView.Get() ?
                frame.temporalParameters : frame.parameters;
            b.heldPts = frame.pts;
            b.heldFence = frame.fence;
            b.heldInputPts = frame.temporalView && view == frame.temporalView.Get() ?
                frame.temporalInputPts : std::array<REFERENCE_TIME, 2>{frame.pts, frame.pts};
            b.heldContributions = frame.temporalView && view == frame.temporalView.Get() ?
                frame.temporalContributions : svdlut::temporal::Contributions{};
            b.heldSignature = frame.signature;
            b.heldSignatureReady = true;
        }
        return view;
    };
    if (current && current->view && sourceSceneAllows(current->pts)) return remember(*current);

    // No original-frame evidence: display the unmodified source briefly,
    // rather than leaking the previous shot's LUT across a cut.
    if (!reference) return nullptr;

    SvdLutRawFrame* previous = nullptr;
    for (auto& frame : b.frames) {
        if ((originalPts != INVALID_TIME && frame.fence != fence) ||
            !frame.view || !frame.signatureReady || frame.pts == INVALID_TIME || frame.pts > pts ||
            pts - frame.pts > svdlut::temporal::MaximumDistancePts ||
            !compatible(frame.pts, frame.signature.data())) continue;
        if (!previous || frame.pts > previous->pts) previous = &frame;
    }
    if (previous) {
        return remember(*previous);
    }
    if (b.heldView && b.heldSignatureReady && b.heldPts != INVALID_TIME &&
        (originalPts == INVALID_TIME || b.heldFence == fence) &&
        pts >= b.heldPts && pts - b.heldPts <= svdlut::temporal::MaximumDistancePts &&
        compatible(b.heldPts, b.heldSignature.data()) &&
        TemporalDepthSpanAllows(m_depth, originalPts, b.heldInputPts) &&
        (originalPts == INVALID_TIME || b.heldInputPts[1] <= originalPts)) {
        return b.heldView.Get();
    }
    return nullptr;
}

// [VE-02 | 2026-11-24 16:39:20 +08:00] Original-frame LUT selection / temporal statistics.
ID3D11ShaderResourceView* CDX11VideoProcessor::SvdLutRawViewForFrame(SvdLutRawFrame& current, REFERENCE_TIME originalPts)
{
    auto& b = m_svdLutRawTest;
    if (!current.view || !current.parameters)
        return current.view.Get();
    // A cut can complete asynchronously after this view was finalized.
    // Fall back to the entry's own raw LUT without allocating or reblending.
    // Keep the cached resource intact for legacy draws / existing references.
    if (current.temporalFinalized) {
        // A fallback centered on an older source may not claim a genuine
        // future span beyond the actual current original.
        if (current.temporalView && TemporalDepthSpanAllows(m_depth, originalPts, current.temporalInputPts) &&
            (originalPts == INVALID_TIME || current.pts == originalPts || current.temporalInputPts[1] <= originalPts))
            return current.temporalView.Get();
        return current.view.Get();
    }
    // Only freeze a *resolved* transform. A one-sample RAW fallback must not
    // permanently discard later ready neighborhood transforms on redraw.

    std::array<SvdLutRawFrame*, 16> candidates{};
    size_t count = 0;
    for (auto& frame : b.frames) {
        if ((originalPts != INVALID_TIME || current.fence == 0) && frame.fence != current.fence) continue;
        if (!frame.view || !frame.parameters || frame.pts == INVALID_TIME) continue;
        if (frame.pts < current.pts - svdlut::temporal::MaximumDistancePts ||
            frame.pts > current.pts + svdlut::temporal::MaximumDistancePts) continue;
        if (originalPts != INVALID_TIME && (!m_depth.SameColorScene(frame.pts, originalPts) ||
            (frame.pts > originalPts && current.pts != originalPts))) continue;
        if (!frame.signatureReady || !current.signatureReady ||
            !TemporalSceneCompatible(b.frames, frame.pts, frame.signature.data(),
                current.pts, current.signature.data())) continue;
        if (count < candidates.size()) candidates[count++] = &frame;
    }
    std::sort(candidates.begin(), candidates.begin() + count, [](const auto* a, const auto* c) {
        return a->pts != c->pts ? a->pts < c->pts : a->fence < c->fence;
    });
    // Restrict to five closest real results on each side, even if the cache
    // contains more. Never fabricate future transforms from old values.
    const auto at = std::find(candidates.begin(), candidates.begin() + count, &current);
    if (at == candidates.begin() + count) return current.view.Get();
    const size_t center = static_cast<size_t>(at - candidates.begin());
    const size_t first = center > svdlut::temporal::NeighborsEachSide ?
        center - svdlut::temporal::NeighborsEachSide : 0;
    const size_t last = (std::min)(count, center + svdlut::temporal::NeighborsEachSide + 1);
    std::array<svdlut::temporal::Sample, svdlut::temporal::MaxWindow> ordered{};
    const size_t samples = last - first;
    for (size_t i = 0; i < samples; ++i) {
        const auto* f = candidates[first + i];
        ordered[i] = {&f->parameters->lut[0][0], f->signature.data(), f->pts, f->colorFeatures.data()};
    }
    // Blend() cannot synthesize a new LUT from only the current sample.
    // This is common during startup, after a cut, and on a repeated pre-draw.
    // Avoid allocating and zeroing a 204-KiB Parameters object on the
    // high-priority presenter just to take Blend()'s RAW/fallback path.
    svdlut::temporal::Summary result{};
    std::shared_ptr<svdlut::Parameters> blended;
    if (samples == 1) {
        result.used = 1; // Same documented result as Blend(one valid sample).
    } else {
        blended = std::make_shared<svdlut::Parameters>();
        constexpr size_t Values = sizeof(svdlut::Parameters::lut) / sizeof(float);
        auto output = std::span<float>(&blended->lut[0][0], Values);
        result = svdlut::temporal::Blend(std::span(ordered.data(), samples), center - first, output);
    }
    if (!result.blended) {
        // With only 1-2 LUTs, the RAW estimator can spike even in a nearly
        // identical picture. Prefer the last trustworthy completed transform
        // over an unfiltered current outlier. Do NOT cross a known shot cut.
        SvdLutRawFrame* previous = nullptr;
        for (auto& frame : b.frames) {
            if ((originalPts != INVALID_TIME || current.fence == 0) && frame.fence != current.fence) continue;
            if (&frame == &current || !frame.view || !frame.signatureReady ||
                !current.signatureReady || frame.pts >= current.pts ||
                current.pts - frame.pts > svdlut::temporal::MaximumDistancePts) continue;
            if (originalPts != INVALID_TIME && !m_depth.SameColorScene(frame.pts, originalPts)) continue;
            const svdlut::temporal::Sample a{nullptr, frame.signature.data(), frame.pts, nullptr};
            const svdlut::temporal::Sample c{nullptr, current.signature.data(), current.pts, nullptr};
            if (!TemporalSceneCompatible(b.frames, frame.pts, frame.signature.data(),
                    current.pts, current.signature.data()) ||
                svdlut::temporal::PictureDistance(a, c) > .035f) continue;
            if (!previous || frame.pts > previous->pts) previous = &frame;
        }
        if (previous) {
            const bool inherit = previous->temporalView &&
                TemporalDepthSpanAllows(m_depth, originalPts, previous->temporalInputPts) &&
                (originalPts == INVALID_TIME || previous->temporalInputPts[1] <= originalPts);
            current.temporalView = inherit ? previous->temporalView : previous->view;
            current.temporalParameters = inherit ? previous->temporalParameters : previous->parameters;
            current.temporalInputPts = inherit ? previous->temporalInputPts :
                std::array<REFERENCE_TIME, 2>{previous->pts, previous->pts};
            current.temporalContributions = inherit ? previous->temporalContributions :
                svdlut::temporal::Contributions{};
            current.temporalFinalized = true;
            return current.temporalView.Get();
        }
        // First result or genuine lighting/cut: use unmodified RAW B.
        return current.view.Get();
    }
    current.temporalView = svdlut::CreateParametersView(m_pDevice, *blended);
    if (current.temporalView) {
        current.temporalParameters = std::move(blended); // B2 metadata, no effect on B1 math
        // Conservative span includes every candidate offered to Blend, even
        // if its robust selection later rejected some. No fabricated inputs.
        current.temporalInputPts = {ordered[0].pts, ordered[samples - 1].pts};
        current.temporalContributions = result.contributions;
        current.temporalFinalized = true;
    }
    return current.temporalView ? current.temporalView.Get() : current.view.Get();
}

// Prime the first decoded/ORIGINAL frames while they are still in the
// Completed Video Buffer, before the normal pre-draw/present deadline.
// Starting the async model only from DrawCompletedSvdLutRaw() left roughly
// one display interval for thumbnail readback + DirectML inference, so the
// early seek/start frames alternated between graded and ungraded output.
// This work uses the same unique-frame capture queue and the existing worker:
// it changes WHEN the 256x256 source thumbnail is captured, not HOW MANY
// times an original frame is evaluated. Never analyze generated MFG frames.
void CDX11VideoProcessor::PrimeSvdLutTemporalFrames()
{
    auto& b = m_svdLutRawTest;
    if (!m_pFilter->m_videoEnhancement.load() ||
        b.failed || m_completedFrames.empty() ||
        !m_completedFence || !m_pDeviceContext ||
        m_currentSwapChainColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
        SourceIsHDR() || m_bVPUseRTXVideoHDR || m_pPSHalfOUtoInterlace) return;
    // [FA-01 | 2026-11-25 14:07 +08:00] Prewarm only device-independent
    // bytecode while frames are buffered; no GPU work and no model dependency.
    if (!m_fastShutdown && !m_pFilter->m_bFlushing) StandalonePerceptualBytecode();
    if (b.activationPts == INVALID_TIME && !VideoEnhancementMayStart(true)) return;
    if (!b.attempted && !StartSvdLutRawTest()) return;
    if (b.model.GetState() != svdlut::ModelWorker::State::Ready) return;
    if (FAILED(PrepareSvdLutRawResources())) { b.failed = true; return; }

    PollSvdLutTemporalQueue();
    const uint64_t completed = m_completedFence->GetCompletedValue();
    if (completed == UINT64_MAX) return;

    // A bounded 125 ms source-media lookahead is enough to initiate a
    // 17-55 ms model dispatch well before display, without buffering the
    // whole 1-2 second Completed queue or outrunning the 16-result ring.
    constexpr REFERENCE_TIME lookahead = 125 * 10'000;
    const REFERENCE_TIME headPts = m_completedFrames.front().pts;
    size_t pending = std::count_if(b.captures.begin(), b.captures.end(),
        [](const auto& c) { return c.pending || bool(c.input); });
    for (const auto& frame : m_completedFrames) {
        if (pending >= 2) break;
        if (frame.sourceColorFinal) break;
        if (frame.phase != mfg::MaxGenerated || frame.pts == INVALID_TIME ||
            frame.pts < headPts || frame.pts - headPts > lookahead ||
            frame.fence > completed || !frame.image.pShaderResource) continue;
        if (std::any_of(b.frames.begin(), b.frames.end(), [&](const auto& f) {
                return f.pts == frame.pts && f.fence == frame.fence;
            })) continue;
        CRect sample;
        if (!sample.IntersectRect(frame.picture, CRect(0, 0,
                frame.image.desc.Width, frame.image.desc.Height)) ||
            sample.Width() < 2 || sample.Height() < 2) continue;
        if (QueueSvdLutTemporalFrame(frame.image, sample, frame.pts, frame.fence)) {
            ++pending;
        }
    }
    // If there was no new thumbnail but a previous one finished, dispatch
    // its ready CPU data now. Never wait for the GPU or the model here.
    PollSvdLutTemporalQueue();
}

// Only borrow READY completed future frames. No enqueue/wait for nonexistent
// future video, no change to original-frame presentation or pacing.
void CDX11VideoProcessor::PrefetchSvdLutRawFuture(const CompletedFrame& current,
    bool geometryChanging)
{
    auto& b = m_svdLutRawTest;
    if (!m_pFilter->m_videoEnhancement.load() || !m_completedFence ||
        m_completedFrames.empty() || geometryChanging) return;
    CRefTime stream;
    if (FAILED(m_pFilter->StreamTime(stream)) ||
        GetCompletedBufferTime(stream).ready < 250 * 10000) return;
    // During low buffer, spend GPU time on original frames, not speculation.
    // Build the upcoming original-frame signature even while the DirectML
    // worker is occupied. Background readback and inference use distinct slots.
    // Keep the outstanding thumbnails bounded; avoid replacing a useful
    // near-future capture with one farther ahead.
    if (std::count_if(b.captures.begin(), b.captures.end(), [](const auto& c) {
            return c.pending || bool(c.input);
        }) >= 2) return;
    const uint64_t finished = m_completedFence->GetCompletedValue();
    if (finished == UINT64_MAX) return;
    // At most one speculative evaluation per displayed frame. Steady-state
    // cost remains one inference per NEW frame (the next frame is reused).
    for (const auto& future : m_completedFrames) {
        if (future.sourceColorFinal) break;
        if (future.phase != mfg::MaxGenerated || future.pts <= current.pts ||
            future.pts > current.pts + svdlut::temporal::MaximumDistancePts ||
            future.fence > finished ||
            future.picture != current.picture || future.projected != current.projected) continue;
        if (std::any_of(b.frames.begin(), b.frames.end(), [&](const auto& f) {
                return f.pts == future.pts && f.fence == future.fence;
            })) continue;
        // Sample directly from the *completed source-size image*. Never
        // render a speculative future into a full-display-size intermediate.
        if (!future.image.pShaderResource) continue;
        CRect sample;
        if (!sample.IntersectRect(future.picture, CRect(0, 0,
                future.image.desc.Width, future.image.desc.Height)) ||
            sample.Width() < 2 || sample.Height() < 2) continue;
        QueueSvdLutTemporalFrame(future.image, sample, future.pts, future.fence);
        break;
    }
}

// B2.1 source-adaptive code-luma participation. B1's selected
// view and temporal LUT are not altered; no additional GPU readback/inference.
// Calibration happens at most once for each (source PTS, selected LUT view).
// MFG-generated frames reuse the nearest ORIGINAL frame's source samples.
// [VE-03 | 2026-11-24 16:39:20 +08:00] Source-conditioned luma participation and temporal release.
std::array<float, 3> CDX11VideoProcessor::SvdLutB2ToneForView(REFERENCE_TIME pts,
    uint64_t fence, ID3D11ShaderResourceView* selected)
{
    auto& b = m_svdLutRawTest;
    constexpr auto identity = svdlut::b2::luma::NoLuma; // safe if B2.1 enabled, evidence unavailable
    if (!selected) return identity;
    if (m_pFilter->m_filterState == State_Paused &&
        b.b2Presented.pts == pts && b.b2Presented.view.Get() == selected &&
        b.b2Presented.tone[0] <= svdlut::b2::luma::MaximumParticipation)
        return b.b2Presented.tone;
    const auto* reference = m_adaptiveTone.sourceComposition ?
        ExactOriginalReference(b.frames, pts, fence) :
        TemporalReferenceFrame(b.frames, pts, fence);
    if (!reference || !reference->signatureReady) return identity;
    if (b.b2CachedView.Get() == selected && b.b2CachedSourcePts == reference->pts &&
        (b.b2CachedRefinedReady || !reference->b2SamplesReady))
        return b.b2CachedTone;

    // B2 follows B1's *original-thumbnail* scene compatibility test. A cut
    // immediately removes the old scene anchor; a moving/lighting-changing
    // shot is allowed to adapt at a measured rate, without chasing each tile.
    const bool withinWindow = b.b2ShotValid &&
        (std::max)(reference->pts, b.b2ShotPts) -
            (std::min)(reference->pts, b.b2ShotPts) <=
                svdlut::temporal::MaximumDistancePts;
    // The very same ORIGINAL PTS can be redrawn with a newer B1 temporal
    // view after future model results arrive. Treat that as SAME shot,
    // rather than reapplying a raw, unanchored B2 estimate.
    const bool sameShot = withinWindow &&
        (reference->pts == b.b2ShotPts || TemporalSceneCompatible(b.frames,
            b.b2ShotPts, b.b2ShotSignature.data(), reference->pts,
            reference->signature.data()));

    // Hard protection of the Completed Video Buffer: if measured B2 CPU work
    // ever becomes expensive and READY buffer is shallow, defer the optional
    // re-calibration. Do NOT skip B1, DirectML or any original video frame.
    // Reuse exact cached LUT/source matches. Under pressure, a new untested
    // candidate uses zero luma participation; a new shot is evaluated normally.
    bool pressure = false;
    if (sameShot && b.b2Analyses >= 8 && m_completingSample) {
        const auto ticks = GetPreciseTicksPerSecond();
        if (ticks && double(b.b2AnalysisTicks) * 1000.0 / double(ticks) /
                double(b.b2Analyses) > .60) {
            CRefTime stream;
            pressure = SUCCEEDED(m_pFilter->StreamTime(stream)) &&
                GetCompletedBufferTime(stream).ready < 200 * 10000;
        }
    }

    svdlut::b2::Tone tone{identity};
    bool measured = false;
    if (pressure) {
        // Changed LUT not measured under pressure: conservative zero luma.
        ++b.b2BudgetSkips;
    } else {
        std::shared_ptr<const svdlut::Parameters> chosen;
        const auto match = [&](const SvdLutRawFrame& frame) {
            if (frame.temporalView.Get() == selected && frame.temporalParameters)
                return frame.temporalParameters;
            if (frame.view.Get() == selected && frame.parameters)
                return frame.parameters;
            return std::shared_ptr<const svdlut::Parameters>{};
        };
        for (const auto& frame : b.frames) {
            chosen = match(frame);
            if (chosen) break;
        }
        if (!chosen && b.heldView.Get() == selected) chosen = b.heldParameters;
        if (chosen) {
            const uint64_t started = GetPreciseTick();
            constexpr size_t Count = sizeof(svdlut::Parameters::lut) / sizeof(float);
            const auto result = svdlut::b2::luma::Analyze(
                reference->b2SamplesReady ?
                    std::span<const float>(reference->b2Samples.data(), reference->b2Samples.size()) :
                    std::span<const float>{},
                std::span<const float>(&chosen->lut[0][0], Count));
            b.b2AnalysisTicks += GetPreciseTick() - started;
            ++b.b2Analyses;
            tone = result.tone;
            measured = result.samples >= 8;
            if (measured && sameShot) {
                svdlut::b2::Tone old{};
                old.gains = b.b2LastTone;
                const float release = reference->pts > b.b2ShotPts ?
                    1.0f - std::exp(-float(reference->pts - b.b2ShotPts) / 1'800'000.0f) : 0.0f;
                tone = svdlut::b2::luma::ShotUpdate(tone, old, release);
            }
        }
    }
    // Only a valid, new ORIGINAL observation advances the shot anchor;
    // synthetic MFG frames and repeated/pre-draw invocations do not.
    if (measured && (!b.b2ShotValid || reference->pts > b.b2ShotPts)) {
        b.b2ShotPts = reference->pts;
        b.b2ShotSignature = reference->signature;
        b.b2ShotValid = true;
        b.b2LastTone = tone.gains;
    } else if (measured && reference->pts == b.b2ShotPts && sameShot) {
        // A revised B1 LUT for the same source frame must remain coherent.
        b.b2LastTone = tone.gains;
    }
    b.b2CachedView = selected;
    b.b2CachedSourcePts = reference->pts;
    b.b2CachedRefinedReady = reference->b2SamplesReady;
    b.b2CachedTone = tone.gains;
    return tone.gains;
}

void CDX11VideoProcessor::RememberPresentedSvdLutB2(REFERENCE_TIME pts, uint64_t fence)
{
    auto& b = m_svdLutRawTest;
    b.b2Presented = {};
    if (!m_pFilter->m_videoEnhancement.load() || !b.active) return;
    // The cached pre-draw may be presented without an additional draw.
    // Match both original PTS and original fence before Present changes it.
    for (const auto& record : b.b2DrawRecords) {
        if (record.pts == pts && record.fence == fence && record.view) {
            b.b2Presented = record;
            vrstartup::Mark(vrstartup::LutPresent);
            if (b.activationPts == INVALID_TIME) b.activationPts = pts;
            break;
        }
    }
}

// The capture entry is shared by the producer and the existing legacy draw.
// Preserve the original pause-replay exclusion and the one nonblocking poll.
bool CDX11VideoProcessor::BeginSvdLutAnalysis(const Tex2D_t& source, const CRect& sample,
    REFERENCE_TIME pts, uint64_t fence, bool allowTemporalCapture)
{
    const auto& b = m_svdLutRawTest;
    if (m_pFilter->m_filterState == State_Paused &&
        b.b2Presented.pts == pts && b.b2Presented.view) return true;
    PollSvdLutTemporalQueue();
    if (allowTemporalCapture) QueueSvdLutTemporalFrame(source, sample, pts, fence);
    return false;
}

// Diagnostic: compare against the ACTUAL source PTS, never the older
// temporal reference used as a fallback. Read existing cache only.
void CDX11VideoProcessor::RecordSourceLutReadiness(REFERENCE_TIME pts, uint64_t fence)
{
    auto& b = m_svdLutRawTest;
    ++b.sourceLutChecks;
    const SvdLutRawFrame* current = nullptr;
    for (const auto& frame : b.frames) {
        if (frame.pts == pts && frame.fence == fence && frame.signatureReady) {
            current = &frame;
            break;
        }
    }
    if (!current) return;
    if (current->view && current->parameters) ++b.sourceLutExactReady;

}

// Diagnostic only: exact synthesis coefficients of the selected view, not
// its conservative dependency span. A shared/inherited view retains its
// original contributing PTS; classify against the actual draw's original.
double CDX11VideoProcessor::SourceLutFutureShare(REFERENCE_TIME pts, ID3D11ShaderResourceView* lut) const
{
    if (!lut || pts < 0) return 0.0;
    const auto& b = m_svdLutRawTest;
    if (b.heldView.Get() == lut) return b.heldContributions.ShareAfter(pts);
    for (const auto& frame : b.frames) {
        if (frame.temporalView.Get() == lut) return frame.temporalContributions.ShareAfter(pts);
    }
    return 0.0; // unblended raw or no retained temporal view
}

// [VE-07 | 2026-11-24 16:39:20 +08:00] Full calibrated temporal grade, then fused perceptual composition.
HRESULT CDX11VideoProcessor::ApplySvdLutRawFrame(const Tex2D_t& source, ID3D11Texture2D* target,
    const CRect& area, const CRect& visible, CPoint offset, REFERENCE_TIME pts, uint64_t fence,
    bool allowTemporalCapture, bool allowDepth, std::optional<bool> analysisPausedReplay)
{
    auto& b = m_svdLutRawTest;
    CRect sampled(visible);
    sampled.OffsetRect(offset);
    ID3D11ShaderResourceView* lut = nullptr;
    REFERENCE_TIME analysisPts=pts;
    uint64_t analysisFence=fence;
    // A redraw after Pause is NOT a new original frame. Preserve the actual
    // presented LUT and gain, even when CompletedLast's fence has changed.
    // Do not enqueue a second model job for a paused redraw.
    // The source producer has already offered its original RGB capture and
    // performed the existing AT observation. Legacy callers keep the original
    // capture/poll here. No retry is added on a failed producer capture.
    const bool pausedB2Replay = analysisPausedReplay.has_value() ? *analysisPausedReplay :
        BeginSvdLutAnalysis(source, sampled, pts, fence, allowTemporalCapture);
    const bool recordSource = m_bShowStats && m_showFeatureStatus.load(std::memory_order_relaxed) &&
        m_adaptiveTone.sourceComposition && !pausedB2Replay &&
        m_pFilter->m_filterState == State_Running && pts >= 0;
    if (pausedB2Replay) {
        lut = b.b2Presented.view.Get();
    } else {
        if(m_adaptiveTone.sourceComposition) {
            // Use the inspected current original, or the actual preceding
            // original if its thumbnail is ready. No millisecond guess, no
            // depth-worker timing dependency and no future-image substitution.
            PollSvdLutTemporalQueue();
            if (recordSource) RecordSourceLutReadiness(pts, fence);
            const auto* reference = SourceOriginalReference(b.frames, pts,
                b.sourceTimeline.PreviousFor(pts), fence, m_depth);
            if (reference) {
                analysisPts = reference->pts;
                analysisFence = reference->fence;
            } else analysisPts = INVALID_TIME;
        }
        if(analysisPts>=0) lut = SvdLutTemporalReadyView(analysisPts, analysisFence,
            m_adaptiveTone.sourceComposition ? pts : INVALID_TIME);
    }
    if (!lut) {
        return S_FALSE;
    }
    const auto b2Tone = SvdLutB2ToneForView(analysisPts, analysisFence, lut);
    // [VE-04] Prefer the fully calibrated fallback if the fused P1 shader fails.
    // Never silently revert to an uncalibrated RAW grade.
    ID3D11PixelShader* drawShader = b.b2LuminanceShader.p;
    float cb[16] = { float(visible.left), float(visible.top),
        float(visible.Width() - 1), float(visible.Height() - 1),
        // [EXP-FADE-0] Valid selected LUT above; no artificial startup ramp.
        m_pFilter->m_videoEnhancement.load()/100.f, float(offset.x), float(offset.y), 0.0f,
        b2Tone[0], b2Tone[1], b2Tone[2], 0.0f, 0, 0, 0, 0 };
    CRect srcRect(area);
    srcRect.OffsetRect(offset);
    // [VE-07] Single draw: B1 -> B2.1 -> B2.2 -> preferred/skin -> output.
    HRESULT hr = ApplyPerceptual(source, target, area, visible, offset, pts, 2, lut,
        b2Tone, true, m_pFilter->m_videoEnhancement.load()/100.f, allowDepth);
    if (hr != S_OK) {
        // Safe partial fallback if the fused shader could not be compiled.
        // Partial fallback retains the requested grade strength.
        if (!drawShader) return S_FALSE;
        cb[12] = BindSvdLutOutputDither(target,!m_adaptiveTone.sourceComposition);
        m_pDeviceContext->UpdateSubresource(b.constants, 0, nullptr, cb, 0, 0);
        m_pDeviceContext->PSSetShaderResources(1, 1, &lut);
        m_pDeviceContext->PSSetSamplers(1, 1, &b.sampler.p);
        hr = TextureCopyRect(source, target, srcRect, area, drawShader,
            b.constants, 0, false);
        ID3D11ShaderResourceView* clear = nullptr;
        ID3D11SamplerState* clearSampler = nullptr;
        m_pDeviceContext->PSSetShaderResources(1, 1, &clear);
        m_pDeviceContext->PSSetShaderResources(4, 1, &clear);
        m_pDeviceContext->PSSetSamplers(1, 1, &clearSampler);
    }
    b.failed = FAILED(hr);
    b.active = hr == S_OK;
    if (b.active) {
        vrstartup::Mark(vrstartup::LutDraw);
        vrstartup::Applied(vrstartup::LutPtsPresent, pts);
        if (recordSource) {
            const double share = SourceLutFutureShare(pts, lut);
            ++b.sourceLutDraws;
            if (share > 0.0) ++b.sourceLutFutureDraws;
            b.sourceLutFutureShareSum += share;
        }
        // Legacy path has no completed-frame present record. Start from the
        // successful draw's media time, without adding a present/wait hook.
        if (!fence && b.activationPts == INVALID_TIME && m_pFilter->m_filterState == State_Running)
            b.activationPts = pts;
    }
    if (b.active) {
        auto& record = b.b2DrawRecords[b.b2DrawSlot++ % b.b2DrawRecords.size()];
        record.pts = pts;
        record.fence = fence;
        record.view = lut;
        record.tone = b2Tone;
    }
    return hr;
}

HRESULT CDX11VideoProcessor::DrawCompletedSvdLutRaw(const CompletedFrame& frame,
    ID3D11Texture2D* target, const CRect& picture, bool geometryChanging)
{
    auto& b = m_svdLutRawTest;
    b.active = false;
    if (!m_pFilter->m_videoEnhancement.load() || !target || b.failed || frame.pts == INVALID_TIME ||
        m_currentSwapChainColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
        SourceIsHDR() || m_bVPUseRTXVideoHDR || m_pPSHalfOUtoInterlace) return S_FALSE;
    if (!b.attempted && !StartSvdLutRawTest()) return S_FALSE;
    if (b.model.GetState() != svdlut::ModelWorker::State::Ready) return S_FALSE;
    if (FAILED(PrepareSvdLutRawResources())) { b.failed = true; return S_FALSE; }
    D3D11_TEXTURE2D_DESC d{};
    target->GetDesc(&d);
    const CRect area(0, 0, d.Width, d.Height);
    CRect visible;
    if (!SupportedSdrFormat(d.Format) || !visible.IntersectRect(picture, area) ||
        visible.Width() < 2 || visible.Height() < 2) return S_FALSE;
    {
        const bool pausedB2Replay = m_pFilter->m_filterState == State_Paused &&
            b.b2Presented.pts == frame.pts && bool(b.b2Presented.view);
        if (!pausedB2Replay) {
            PollSvdLutTemporalQueue();
            // CompletedFrame::mfg is true for generated AND original MFG outputs.
            // Only phase == MaxGenerated identifies a real/original frame.
            // Sample content directly from the already-completed BGRA surface,
            // even if presentation will later resize/letterbox. This avoids
            // drawing an entire output-sized intermediate just to capture 256^2.
            // MFG generated frames (phase != MaxGenerated) borrow the original grade; otherwise
            // a 30->60 conversion doubles B inference work for little benefit.
            if (frame.phase == mfg::MaxGenerated && frame.image.pShaderResource) {
                CRect sampled;
                if (sampled.IntersectRect(frame.picture, CRect(0, 0,
                        frame.image.desc.Width, frame.image.desc.Height)) &&
                    sampled.Width() >= 2 && sampled.Height() >= 2)
                    QueueSvdLutTemporalFrame(frame.image, sampled, frame.pts, frame.fence);
            }
            // If no grade exists yet, allow the normal DrawCompletedVideo path
            // to render the original ONCE; do not draw it to b.picture and again
            // to the backbuffer during model warmup/slowdown.
            // Prefetch cannot depend on a previous grade already being visible;
            // it is needed most during warmup and after a backlog.
            PrefetchSvdLutRawFuture(frame, geometryChanging);
            if (!SvdLutTemporalReadyView(frame.pts, frame.fence)) return S_FALSE;
        }
    }
    const auto& input = frame.image.desc;
    if (frame.picture == picture && input.Width == d.Width && input.Height == d.Height &&
        input.Format == d.Format && frame.image.pShaderResource) {
        const auto hr = ApplySvdLutRawFrame(frame.image, target, area, visible, CPoint(0, 0), frame.pts, frame.fence, frame.phase == mfg::MaxGenerated,
            !geometryChanging && frame.picture == area);
        return hr;
    }
    if (FAILED(EnsureSvdLutRawPicture(d.Format, d.Width, d.Height))) { b.failed = true; return S_FALSE; }
    const auto drawn = DrawCompletedVideo(frame, b.picture.pTexture, picture, geometryChanging, &area);
    if (drawn != S_OK) return drawn;
    const auto hr = ApplySvdLutRawFrame(b.picture, target, area, visible, CPoint(0, 0), frame.pts, frame.fence, frame.phase == mfg::MaxGenerated);
    return hr;
}

void CDX11VideoProcessor::DrawSvdLutRaw(ID3D11Texture2D* target, const CRect& picture,
    REFERENCE_TIME pts,bool allowTemporalCapture)
{
    auto& b = m_svdLutRawTest;
    b.active = false;
    if (!m_pFilter->m_videoEnhancement.load() || !target || b.failed || pts == INVALID_TIME ||
        m_currentSwapChainColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
        SourceIsHDR() || m_bVPUseRTXVideoHDR || m_pPSHalfOUtoInterlace) return;
    if (!b.attempted && !StartSvdLutRawTest()) return;
    if (b.model.GetState() != svdlut::ModelWorker::State::Ready) return;
    if (FAILED(PrepareSvdLutRawResources())) { b.failed = true; return; }
    D3D11_TEXTURE2D_DESC d{};
    target->GetDesc(&d);
    CRect visible;
    if (!SupportedSdrFormat(d.Format) ||
        !visible.IntersectRect(picture, CRect(0, 0, d.Width, d.Height)) ||
        visible.Width() < 2 || visible.Height() < 2) return;
    const UINT w = static_cast<UINT>(visible.Width());
    const UINT h = static_cast<UINT>(visible.Height());
    if (FAILED(EnsureSvdLutRawPicture(d.Format, w, h))) { b.failed = true; return; }
    const D3D11_BOX box{UINT(visible.left), UINT(visible.top), 0,
        UINT(visible.right), UINT(visible.bottom), 1};
    m_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
    m_pDeviceContext->CopySubresourceRegion(b.picture.pTexture, 0, 0, 0, 0, target, 0, &box);
    ApplySvdLutRawFrame(b.picture, target, visible, visible,
        CPoint(-visible.left, -visible.top), pts, 0,allowTemporalCapture);
}
