// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d11_4.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>
#include <string>
#include <cstdint>
#include <atomic>
#include "FlowMotionCheck.h"
#include "../Depth/DepthPhase.h"
#include "../Edition/PlaybackCancellation.h"
class CDepth;

namespace mfg {
// One source frame owns an independent reference to its full-resolution D3D11
// snapshot. The MFG bank may be recycled, but this source must not be overwritten
// until the presenter releases the final reference.
struct OriginalSnapshot {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    // Only Native D3D12 sessions allocate shareable snapshots. The opened
    // native-device alias is owned by this snapshot for its entire queue lifetime.
    Microsoft::WRL::ComPtr<ID3D12Resource> nativeView;
};
struct DepthInput {
    CDepth& source;
    RECT picture;
    SIZE modelSize;
    bool captureSource = true;
    bool applyDepth = true;
};
struct DifferenceTiles;
struct FrameGeometry {
    RECT picture; // video rectangle in MFG input pixels
    RECT crop;    // decoder source crop
    RECT present; // video rectangle in presentation pixels
    const DifferenceTiles* differences = nullptr; // Borrowed only during Generate.
    bool colorBuffersHDR = false; // Active PQ output, independent of texture bit depth.
    // Borrowed only during Generate. Full-frame flow accepts one interior
    // phase per output, in increasing order. Empty means uniform spacing.
    std::span<const float> flowPhases{};
};
struct Batch {
    uint64_t serial=0;
    unsigned generated=0;
    int64_t previous=0,current=0;
    std::shared_ptr<OriginalSnapshot> original;
};
// Borrowed resources: caller must hold RendererLock while using them.
// SRVs are created once when the bank is allocated, not on every Present.
struct FrameSurface {
    ID3D11Texture2D* texture=nullptr;
    ID3D11ShaderResourceView* view=nullptr;
    bool pending=false; // GPU producer has not signalled completion yet
    uint64_t serial = 0;
    DepthPhase depthPhase{};
};
struct MotionOverlay {
    ID3D11ShaderResourceView* view = nullptr;
    RECT picture{};
    ID3D11ShaderResourceView* active = nullptr;
};
class Session {
    struct Impl;
    struct WarmupJob;
    std::unique_ptr<Impl> impl_;
    std::unique_ptr<WarmupJob> warmup_;
    unsigned char preset_ = 0;
    bool flowOnly_ = false;
    std::wstring status_;
    std::atomic<bool> failed_{false};
    mpcvr::edition::PlaybackCancellation::Ticket cancellation_;
    static std::mutex s_retiredWarmupMutex;
    static std::vector<std::unique_ptr<WarmupJob>> s_retiredWarmups;
    static void ReapRetiredWarmups();
    static void RetireWarmup(std::unique_ptr<WarmupJob> job);
public:
    Session();~Session();
    bool FlowOnly() const { return flowOnly_; }
    void SetFlowOnly(bool enabled) {
        if (flowOnly_ == enabled) return;
        FastShutdown();
        flowOnly_ = enabled;
        status_.clear();
    }
    unsigned char RequestedPreset() const { return preset_; }
    // Called at an empty generation boundary. Retire a pending warmup and
    // its session together, even when a preset changes both selections.
    void SelectLiveBackend(bool flow, unsigned char preset);
    // Called after retiring the old playback route. Discard any old warmup too.
    void SetPreset(unsigned char preset) {
        if (preset_ == preset) return;
        FastShutdown();
        preset_ = preset;
        status_.clear();
    }
    // Called under RendererLock before each source submission or preroll.
    void SetCancellation(mpcvr::edition::PlaybackCancellation::Ticket ticket);
    // Preroll-only initialization: allocate NGX/flow/GPU resources without
    // submitting a frame, advancing history, or starting the presenter.
    bool Warmup(ID3D11Device1* device, ID3D11DeviceContext1* context,
        ID3D11Texture2D* image, unsigned multiplier,
        bool nativeSharedOriginals = false);
    bool HasWarmupJob() const noexcept { return warmup_ != nullptr; }
    // True when the session is ready or initialization failed permanently.
    bool PollWarmup(ID3D11Device1* device, ID3D11DeviceContext1* context,
        ID3D11Texture2D* image);
    bool Generate(ID3D11Device1* device,ID3D11DeviceContext1* context,ID3D11Texture2D* image,
        unsigned multiplier,int64_t timestamp,Batch& batch,
        bool nativeSharedOriginals = false, bool inspectMotion = false, const DepthInput* depth = nullptr,
        const FrameGeometry* geometry = nullptr);
    FlowMotion TakeFlowMotion(int64_t pts);
    // x1 Auto: keep the source frame in the SAME queued presenter without NGX.
    bool CaptureOriginal(ID3D11Texture2D* image,int64_t timestamp,Batch& batch,const DepthInput* depth,
        const FrameGeometry& geometry);
    bool CanReplayOriginal(ID3D11Device1* device, ID3D11Texture2D* next, const OriginalSnapshot& original,
        int64_t pts, const FrameGeometry& geometry) const;
    // Non-blocking completion and NGX validity check for a synthetic phase.
    // No presentation lock or CPU fence wait is performed here.
    bool Ready(uint64_t serial,unsigned index) const;
    FrameSurface Frame(uint64_t serial,unsigned index,int64_t current = -1) const;
    MotionOverlay OverlayMotion(uint64_t serial, int64_t pts) const;
    // Mark the generated bank as consumed AFTER D3D11 presentation work is
    // enqueued. The producer waits for this fence before reusing its outputs.
    void MarkConsumed(uint64_t serial);
    bool AsyncProducer() const;
    // Reserve the bank actually used by the next Generate() call. Called
    // under RendererLock while accepting a CompletedFrame source sample.
    std::optional<uint64_t> ReserveNextBankSerial(bool requirePresenterReadComplete,
        std::span<const uint64_t> protectedGroups) const;
    void ClearNextBankReservation();
    bool GenerationPending(uint64_t serial) const;
    uint64_t BusyFallbacks() const;
    unsigned BankCount() const;
    // Current runtime ceiling, which can decrease after an NGX rejection.
    unsigned MaxAvailableMultiplier() const;
    SIZE InputSize() const;
    SIZE GeneratedSize() const;
    bool UsesDepth() const;
    std::wstring WorkDescription() const;
    void Reset();
    void FastShutdown();
    void ResetHistory();
    void ResetDepthHistory();
    bool Failed() const {return failed_;}
    const std::wstring& Status() const {return status_;}
};
}
