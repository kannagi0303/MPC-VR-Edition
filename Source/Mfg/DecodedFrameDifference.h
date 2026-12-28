// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <vector>

namespace mfg {
class CadenceReadback;

enum class FrameDifference { Unknown, Different, Duplicate, Cut, LowMotion };

// pixels == 0 means no complete reduction (including an early CPU veto).
// maxSum and maxOver16 refer to overlapping 16x16 windows on the 8x8 grid.
struct DifferenceSummary {
    uint64_t pixels = 0, sum = 0, over8 = 0, over16 = 0;
    unsigned maxSum = 0, maxOver16 = 0;
    double Mean() const { return pixels ? double(sum) / double(pixels) : 0.; }
    bool WithinReconstructionBounds() const {
        return pixels && sum * 100 <= pixels * 12 && over8 * 10000 <= pixels * 6 &&
            over16 * 100000 <= pixels * 15 && maxSum <= 16384 && maxOver16 <= 256;
    }
};

struct DifferenceTiles {
    ID3D11ShaderResourceView* view = nullptr;
    RECT visible{};
    int64_t previous = -1, current = -1;
    // Optional adjacent current->next comparison. Same borrow lifetime as view.
    ID3D11ShaderResourceView* nextView = nullptr;
};

// Compares the decoded planes before any temporal upscaling. The GPU reads
// the visible picture; the CPU reads only the reduction counters.
class DecodedFrameDifference {
public:
    static constexpr size_t PreviewCount = 7;

private:
    template<class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct Picture {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> luma, chroma;
        // Stay with the actual retained texture even across skipped repeats.
        int64_t pts = -1;
        RECT visible{};
        uint64_t ticket = 0;
    };

    // The summary scratch UAV is shared. The CPU copy and the GPU tiles belong
    // to one pair until the renderer has consumed both.
    struct Comparison {
        ComPtr<ID3D11Buffer> readback;
        ComPtr<ID3D11UnorderedAccessView> write;
        ComPtr<ID3D11ShaderResourceView> read;
        uint64_t fence = 0;
        uint64_t anchor = 0;
        int64_t previous = -1;
        std::array<UINT, 6> counters{};
        bool mapped = false;
    };
    struct Preview {
        Comparison adjacent, across;
        uint64_t ticket = 0;
        int64_t pts = -1;
        RECT visible{};
    };

    ComPtr<ID3D11Device1> device_;
    ComPtr<ID3DDeviceContextState> state_;
    ComPtr<ID3D11ComputeShader> compare_, reduce_;
    ComPtr<ID3D11ComputeShader> sketch_;
    ComPtr<ID3D11Buffer> sketchBuffer_;
    ComPtr<ID3D11UnorderedAccessView> sketchView_;
    ComPtr<ID3D11Buffer> area_, result_;
    ComPtr<ID3D11UnorderedAccessView> resultView_;
    ComPtr<ID3D11DeviceContext4> fenceContext_;
    ComPtr<ID3D11Fence> fence_;
    uint64_t fenceValue_ = 0;
    unsigned consecutiveBusy_ = 0;
    Picture previous_, current_;
    Comparison active_;
    // Keep the last two for A->B / A->C. Older slots can transfer ownership
    // to Submit. Allow four future frames plus one staged before queue admission.
    std::array<Picture, 6> staging_{};
    std::array<Preview, PreviewCount> previews_{};
    uint64_t ticket_ = 0, epoch_ = 0, queuedSuccessor_ = 0;
    bool nonBlocking_ = false;
    unsigned previewSpan_ = 0;
    UINT width_ = 0, height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool ready_ = false, pending_ = false, gpuAnchor_ = false, cpuAnchor_ = false;
    bool tilesAvailable_ = false;
    HRESULT readbackResult_ = S_FALSE;
    int64_t previousPts_ = -1, pendingPts_ = -1;
    uint64_t pixels_ = 0;
    std::vector<BYTE> previousCpu_, currentCpu_;
    size_t cpuPitch_ = 0, cpuHeight_ = 0;
    int64_t cpuPreviousPts_ = -1, cpuPendingPts_ = -1;
    FrameDifference cpuResult_ = FrameDifference::Unknown;
    DifferenceSummary cpuSummary_;

    bool Initialize(ID3D11Device1* device, const D3D11_TEXTURE2D_DESC& source);
    bool AllocatePicture(Picture& picture);
    bool AllocateComparison(Comparison& pair);
    void Dispatch(ID3D11DeviceContext1* context, const Picture& a, const Picture& b, Comparison& pair);
    HRESULT TryRead(ID3D11DeviceContext1* context, Comparison& pair) const;
    bool CouldSkip(ID3D11DeviceContext1* context, Comparison& pair, const RECT& visible) const;
    bool Adopt(uint64_t ticket, int64_t retainedPts);

public:
    unsigned PreviewSpan() const { return previewSpan_; }
    void SetQueuedSuccessor(uint64_t ticket) { queuedSuccessor_ = ticket; }
    void ClearPreview();
    uint64_t Stage(ID3D11Device1* device, ID3D11DeviceContext1* context, ID3D11Texture2D* source,
                   UINT slice, const RECT& visible, int64_t pts, uint64_t epoch, CadenceReadback* sketch = nullptr);
    void Reset() {
        ClearPreview();
        previewSpan_ = 0;
        previousPts_ = pendingPts_ = cpuPreviousPts_ = cpuPendingPts_ = -1;
        pending_ = gpuAnchor_ = cpuAnchor_ = false;
        tilesAvailable_ = false;
        consecutiveBusy_ = 0;
    }
    void Submit(ID3D11Device1* device, ID3D11DeviceContext1* context, ID3D11Texture2D* source,
                UINT slice, const RECT& visible, int64_t pts, uint64_t ticket = 0, int64_t retainedPts = -1);
    void SubmitCpuNv12(const BYTE* source, size_t pitch, size_t height, const RECT& visible, int64_t pts,
                       bool measureLowMotion);
    // Leave the normal post-conversion readback and its retry budget intact
    // when the producer has caught up with the GPU.
    bool ReadyForEarlyRead(int64_t pts) const {
        return pts >= 0 && (cpuPendingPts_ == pts ||
            (pending_ && pendingPts_ == pts && fence_ && fence_->GetCompletedValue() >= active_.fence));
    }
    FrameDifference Take(ID3D11DeviceContext1* context, int64_t pts, bool measureLowMotion,
                         DifferenceSummary* summary = nullptr);
    // Borrow after Take, before KeepCurrent. Issue reads on the same immediate
    // context before the next Submit or Reset. Never retain in a queued batch.
    DifferenceTiles BorrowTiles(int64_t previous, int64_t current) const;
    // Only a retained original becomes the reference for later comparisons.
    void KeepCurrent(int64_t pts);
    HRESULT ReadbackResult() const { return readbackResult_; }
};

} // namespace mfg
