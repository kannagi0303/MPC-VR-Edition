// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "Helper.h"
#include "DX11VideoProcessor.h"
#include "VideoRenderer.h"
#include "Depth/DecodedFrameLookahead.h"
#include <ID3DVideoMemoryConfiguration.h>

// RendererLock. The timing sketch and the full decoded comparison have
// separate readiness and no additional allocator leases.
void CDX11VideoProcessor::StageCadenceSample(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch)
{
    using Sketch = mfg::LumaSketch;
    const auto size = m_cadenceSamples.size();
    if (epoch != m_cadenceEpoch || !EqualRect(&m_cadenceRect, &m_srcRect) ||
        pts <= m_cadenceSamples[(m_cadenceNext + size - 1) % size].pts) {
        for (auto& item : m_cadenceSamples) item.pts = -1;
        m_mfgDecodedDifference.ClearPreview();
        m_cadenceEpoch = epoch;
        m_cadenceRect = m_srcRect;
    }
    auto& entry = m_cadenceSamples[m_cadenceNext];
    m_cadenceNext = (m_cadenceNext + 1) % size;
    entry.pts = -1;
    entry.identity = reinterpret_cast<uintptr_t>(sample);
    entry.differenceTicket = 0;
    entry.mapped = false;
    entry.analysis.Begin(++m_cadenceSerial);
    const auto& r = m_srcRect;
    if (!sample || !m_pDevice || !m_pDeviceContext || m_srcDXGIFormat != DXGI_FORMAT_NV12 ||
        r.left < 0 || r.top < 0 || r.Width() < 128 || r.Height() < int(2*Sketch::Rows) ||
        ((r.left | r.right | r.top | r.bottom) & 1)) return;
    const unsigned width = r.Width();
    CComQIPtr<IMediaSampleD3D11> decoded(sample);
    if (!decoded) {
        BYTE* data = nullptr;
        const auto length = sample->GetActualDataLength();
        if (m_srcPitch < r.right || length <= 0 || int64_t(m_srcPitch)*r.bottom > length ||
            FAILED(sample->GetPointer(&data)) || !data) return;
        entry.analysis.luma = Sketch::Read(data + size_t(r.top)*m_srcPitch + r.left, m_srcPitch, width, r.Height());
        entry.mapped = true;
    } else {
        CComPtr<ID3D11Texture2D> texture;
        UINT slice = 0;
        if (FAILED(decoded->GetD3D11Texture(0, &texture, &slice)) || !texture) return;
        // The newest sketch may be needed by the very next decision. Put it
        // ahead of the full comparison and include it in the same GPU flush.
        entry.differenceTicket = m_mfgDecodedDifference.Stage(m_pDevice, m_pDeviceContext,
            texture, slice, r, pts, epoch, &entry.readback);
        if (!entry.differenceTicket && !entry.readback.Submit(m_pDevice, m_pDeviceContext, texture, slice, r))
            return;
    }
    entry.pts = pts;
}

void CDX11VideoProcessor::PrepareCadencePreview(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch)
{
    m_cadencePreview.Clear();
    m_mfgDecodedDifference.SetQueuedSuccessor(0);
    if (!sample || !epoch || epoch != m_cadenceEpoch || !EqualRect(&m_cadenceRect, &m_srcRect) ||
        !m_pFilter->m_depthLookahead ||
        !m_pDeviceContext || !MfgFrameAnalysisEligible() || CanProjectJvr()) return;
    const auto size = m_cadenceSamples.size();
    size_t pos = 0;
    while (pos < size && m_cadenceSamples[pos].pts != pts) ++pos;
    if (pos == size || m_cadenceSamples[pos].identity != reinterpret_cast<uintptr_t>(sample)) return;
    // Even with fewer than two future pictures, this exact pair may be ready.
    if (m_completedTarget) m_completedTarget->differenceTicket = m_cadenceSamples[pos].differenceTicket;
    const auto future = m_pFilter->m_depthLookahead->FutureOriginals(epoch, pts);
    // Stage precedes queue admission. Only trust the immediate successor from
    // this delivery, independent of whether its CPU sketch is ready.
    const auto& successor = m_cadenceSamples[(pos + 1) % size];
    if (future[0] && successor.pts > pts &&
        successor.identity == reinterpret_cast<uintptr_t>(future[0].p))
        m_mfgDecodedDifference.SetQueuedSuccessor(successor.differenceTicket);
    if (!future[1]) return;
    const mfg::CadencePreview::Original* previous = nullptr;
    auto append = [&](size_t index, REFERENCE_TIME expected, IMediaSample* source) {
        auto& entry = m_cadenceSamples[index % size];
        if (entry.pts < 0 || entry.pts != expected) return false;
        if (source && entry.identity != reinterpret_cast<uintptr_t>(source)) return false;
        if (!entry.mapped) {
            if (!entry.readback.TryRead(m_pDeviceContext, entry.analysis.luma)) return false;
            entry.mapped = true;
        }
        m_cadencePreview.Append(entry.pts, entry.analysis, previous);
        previous = &entry.analysis;
        return true;
    };
    const auto prev = (pos + size - 1) % size;
    const auto prevPts = m_cadenceSamples[prev].pts;
    if (prevPts >= pts || !append(prev, prevPts, nullptr) || !append(pos, pts, sample)) return;
    for (size_t i = 0; i < future.size(); ++i) {
        if (i == DecodedFrameLookahead::PreferredFutureCount && !m_cadencePreview.NeedsFourth()) break;
        const auto& next = future[i];
        REFERENCE_TIME start = -1, end = -1;
        if (!next || next->GetTime(&start, &end) != S_OK || !append(++pos, start, next)) break;
    }
}
