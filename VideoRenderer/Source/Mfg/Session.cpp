// SPDX-License-Identifier: GPL-3.0-or-later
#include "stdafx.h"
#include "Edition/StartupTiming.h"
#include "Session.h"
#include "FlowInterpolation.h"
#include "Runtime.h"
#include "DlssCaptureCamera.h"
#include "MotionShaders.h"
#include "MotionCorrection.h"
#include "Edition/FixedShaderBytecode.h"
#include "GpuBankTimeline.h"
#include "BankSelection.h"
#include "DLSS/DlssOpticalFlow.h"
#include "Depth/Depth.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <initializer_list>
#include <vector>
#include <mutex>
#include <stdexcept>
#include <source_location>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>
#include <thread>
#include "Letterbox.h"
#include "LetterboxTrace.h"
using Microsoft::WRL::ComPtr;
#pragma comment(lib,"d3d12.lib")
#pragma comment(lib,"d3dcompiler.lib")
namespace mfg {
namespace {
// Optional environment override: MPCVR_MFG_MAX_HEIGHT=1080, 1440, 2160,
// or 0 to disable the cap. By default the MFG session keeps the full
// upstream size instead of clamping to a fixed manager-style height.
// Read once per newly created MFG session.
UINT MaxGenerationHeight() {
    wchar_t text[16]{};
    const DWORD length=GetEnvironmentVariableW(L"MPCVR_MFG_MAX_HEIGHT",text,_countof(text));
    if(!length || length>=_countof(text)) return std::numeric_limits<UINT>::max();
    wchar_t* end=nullptr;
    const unsigned long value=std::wcstoul(text,&end,10);
    if(end==text || *end!=L'\0') return std::numeric_limits<UINT>::max();
    if(value==0) return std::numeric_limits<UINT>::max();
    return value>=360 && value<=8192 ? static_cast<UINT>(value) : std::numeric_limits<UINT>::max();
}
bool PinModuleForBackgroundShutdown() {
    static std::once_flag once;
    static bool pinned = false;
    std::call_once(once, [] {
        HMODULE module = nullptr;
        pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&PinModuleForBackgroundShutdown), &module) != FALSE;
    });
    return pinned;
}

bool AsyncProducerEnabled() {
    static const bool enabled=[] {
        wchar_t value[8]{};
        const DWORD n=GetEnvironmentVariableW(L"MPCVR_MFG_ASYNC_PRODUCER",value,_countof(value));
        if(n) return value[0]!=L'0';
        // Disabling the Live Flow group scheduler is the complete rollback
        // switch: use the old synchronous producer with the old flat queue.
        wchar_t group[8]{};
        return GetEnvironmentVariableW(L"MPCVR_MFG_LIVEFLOW_CORE",group,_countof(group))==0 ||
               group[0]!=L'0';
    }();
    return enabled;
}
void Check(HRESULT hr,const std::source_location& at=std::source_location::current()) {
    if(FAILED(hr)) throw std::runtime_error(std::format("MFG HRESULT 0x{:08X} at Session.cpp:{}",unsigned(hr),at.line()));
}
D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER v{};v.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;v.Transition.pResource=r;
    v.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;v.Transition.StateBefore=a;v.Transition.StateAfter=b;
    return v;
}
void Transitions(ID3D12GraphicsCommandList* l,std::initializer_list<D3D12_RESOURCE_BARRIER> barriers) {
    l->ResourceBarrier(static_cast<UINT>(barriers.size()),barriers.begin());
}
struct Shared {
    ComPtr<ID3D12Resource> d12;ComPtr<ID3D11Texture2D> d11;
    ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;
    FlowTexture interpolated; // Full flow writes directly on the D3D11 immediate context.
    void Create(ID3D12Device* d,ID3D11Device1* v,UINT w,UINT h,DXGI_FORMAT format,bool output) {
        // Match Plus's proven D3D11-origin NT-handle sharing path.
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;td.Format=format;
        td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(output)td.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        td.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED;
        const auto created=v->CreateTexture2D(&td,nullptr,&d11);
        if(FAILED(created))throw std::runtime_error(std::format("Shared D3D11 texture format={} bind=0x{:X} misc=0x{:X}: 0x{:08X}",unsigned(format),td.BindFlags,td.MiscFlags,unsigned(created)));
        ComPtr<IDXGIResource1> resource;Check(d11.As(&resource));
        HANDLE handle=nullptr;Check(resource->CreateSharedHandle(nullptr,DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,nullptr,&handle));
        const HRESULT hr=d->OpenSharedHandle(handle,IID_PPV_ARGS(&d12));CloseHandle(handle);Check(hr);
        Check(v->CreateShaderResourceView(d11.Get(),nullptr,&srv));Check(v->CreateRenderTargetView(d11.Get(),nullptr,&rtv));
    }
};
ComPtr<ID3D12Resource> Buffer(ID3D12Device* d,UINT bytes,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state,D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE) {
    D3D12_HEAP_PROPERTIES hp{};hp.Type=type;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=bytes;
    rd.Height=rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;rd.Flags=flags;
    ComPtr<ID3D12Resource> r;Check(d->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,state,nullptr,IID_PPV_ARGS(&r)));return r;
}
}
struct Session::Impl {
    ComPtr<ID3D11Device1> device11;ComPtr<ID3D11DeviceContext1> context;
    ComPtr<ID3D11Device5> device5;ComPtr<ID3D11DeviceContext4> context4;
    ComPtr<ID3D12Device> device12;ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> list;
    // Keep D3D11->D3D12 input and D3D12->CPU completion timelines separate.
    // On one shared fence an input signal could jump past a still-running
    // D3D12 completion value, making an unfinished bank look reusable.
    ComPtr<ID3D12Fence> fence,inputFence,presentFence;
    ComPtr<ID3D11Fence> inputFence11,presentFence11;
    ComPtr<ID3DDeviceContextState> state;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> copy,luma,vectors,nativePair;ComPtr<ID3D11Buffer> constants;
    // This buffer is private to this Impl; no other pass writes it. Retain
    // the last uploaded payload across context-state swaps and history resets.
    std::array<int,12> uploadedCopyParams{};
    bool copyParamsUploaded=false;
    void UpdateCopyConstants(const std::array<int,12>& params) {
        if(copyParamsUploaded && uploadedCopyParams==params) return;
        context->UpdateSubresource(constants.Get(),0,nullptr,params.data(),0,0);
        uploadedCopyParams=params;
        copyParamsUploaded=true;
    }
    // Real frames retain the full swapchain resolution, while NGX works at a
    // capped resolution.  One native copy per bank also acts as the source SRV.
    // Do not reuse a single sourceCopy for frames still queued to Present.
    struct Bank {
        std::shared_ptr<OriginalSnapshot> original;
        // A bank retains both endpoints until its last generated phase is consumed.
        std::shared_ptr<OriginalSnapshot> flowPrevious;
        FlowField flowField;
        Shared real,depth,motion;
        PictureTexture activePicture;
        std::array<Shared,MaxGenerated> generated;
        std::array<ComPtr<ID3D12Resource>,MaxGenerated> disabled;
        ComPtr<ID3D12Resource> readback;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        uint64_t serial=0;
        GpuBankTimeline timeline;
        unsigned generatedCount=0;
        // Interpolation can be deferred until the next pair or presentation.
        // Store the actual shader phases with this pair, never with the session.
        std::array<float,MaxGenerated> flowPhases{};
        void SetFlowPhases(std::span<const float> requested) {
            flowPhases.fill(0.f);
            if (requested.empty() || requested.size() != generatedCount) return;
            std::array<float,MaxGenerated> quantized{};
            unsigned previousTick = 0;
            for (unsigned i = 0; i < generatedCount; ++i) {
                const float phase = requested[i];
                if (!(phase > 0.f && phase < 1.f)) return;
                const unsigned tick = unsigned(phase * 256.f + .5f);
                if (tick <= previousTick || tick >= 256) return;
                quantized[i] = float(tick) / 256.f;
                previousTick = tick;
            }
            flowPhases = quantized;
        }
        float Phase(unsigned index) const {
            return flowPhases[index] > 0.f ? flowPhases[index]
                : float(index + 1) / float(generatedCount + 1);
        }
        RECT motionPicture{};
        int64_t motionPrevious = -1, motionCurrent = -1;
        uint64_t depthGeneration = 0;
        bool phaseEligible = false;
        bool checked=false,valid=false,multiplierRetry=false;
    };
    std::array<Bank,4> banks;
    // Original-only samples must not borrow a producer bank. In particular,
    // changing Bank::serial while NGX is still writing invalidates an older
    // generated group before its producer fence has completed.
    std::shared_ptr<OriginalSnapshot> fallbackOriginal;
    // Count rendered originals, including capture-only intervals. A retained
    // snapshot can be replayed to prime NGX without rendering a new original.
    unsigned long long backbufferFrameId = 0;
    int64_t fallbackPts = -1;
    FrameGeometry fallbackGeometry{};
    bool BeginOriginal(ID3D11Texture2D* image, int64_t pts) {
        const bool replay = fallbackOriginal && fallbackPts == pts && image == fallbackOriginal->texture.Get();
        if (!replay) ++backbufferFrameId;
        fallbackPts = -1;
        return replay;
    }
    struct BankReservation {
        unsigned index = 0;
        uint64_t sessionSerial = 0;
        uint64_t previousBankSerial = 0;
    };
    std::optional<BankReservation> nextBankReservation;
    unsigned activeBanks=3; // 2/3/4 selectable, 4 supports longer Live Flow group retention.
    ComPtr<ID3D12Resource> zero;
    CDlssOpticalFlow flow;
    Letterbox letterbox;
    LetterboxTrace letterboxTrace;
    RECT lastPicture{};
    bool detectBars = true;
    bool depthActive = false;
    UINT w=0,h=0,sourceW=0,sourceH=0,multiplier=0,allocated=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    D3D11_TEXTURE2D_DESC originalDesc{};
    std::shared_ptr<OriginalSnapshot> NewOriginal() {
        auto image=std::make_shared<OriginalSnapshot>();
        Check(device11->CreateTexture2D(&originalDesc,nullptr,&image->texture));
        Check(device11->CreateShaderResourceView(image->texture.Get(),nullptr,&image->view));
        return image;
    }
    // A queued source frame is holding the old texture: allocate a fresh one
    // rather than copying over pixels which have not been presented yet.
    void Capture(Bank& bank, ID3D11Texture2D* image) {
        if(!bank.original || bank.original.use_count() != 1) bank.original=NewOriginal();
        context->CopyResource(bank.original->texture.Get(),image);
    }
    uint64_t serial=0,value=0,pendingValue=0,inputValue=0,presentValue=0;
    int64_t previous=-1;
    std::optional<uint64_t> previousDepthGeneration;
    FlowMotionCheck motionCheck;
    MotionCorrection motionCorrection;
    MotionCorrection reverseCorrection; // GPU resources allocated only for full-frame flow.
    FlowInterpolation interpolator;
    // One detached grid is enough: when B->C arrives, draw A->B with
    // P->A and B->C, then retain A->B in its place for the next interval.
    FlowField flowHistory;
    uint64_t flowHistorySerial = 0;
    ULONGLONG flowLookaheadUntil = 0;
    bool flowOnly = false;
    bool FlowOnly() const { return flowOnly; }
    std::shared_ptr<OriginalSnapshot> lastOriginal;
    bool motionCorrectionSubmitted = false;
    bool pending=false,asyncProducer=AsyncProducerEnabled();HANDLE event=nullptr;
    mpcvr::edition::PlaybackCancellation::Ticket cancellation;
    uint64_t busyFallbacks=0;
    Runtime runtime; // destroyed before resources, after caller has drained GPU.
    // Retain pending sessions until BOTH the producer and D3D11 presenter are
    // finished. A seek or resize can retire another session before that happens.
    inline static std::vector<std::unique_ptr<Impl>> retired;
    inline static std::mutex retiredMutex;
    ~Impl() {if(event) CloseHandle(event);}
    bool Safe() const {
        if(!device12 || FAILED(device12->GetDeviceRemovedReason())) return true;
        const bool generatedDone=!pending ||
            (pendingValue && fence->GetCompletedValue()>=pendingValue);
        const bool sampledDone=!presentValue ||
            (presentFence && presentFence->GetCompletedValue()>=presentValue);
        return generatedDone && sampledDone;
    }
    // A cancelled CPU wait does not cancel GPU commands. Reset/FastShutdown
    // keep submitted resources alive until their producer/presenter fences retire.
    bool WaitForFenceOrCancel() const {
        if (cancellation && cancellation->Cancelled()) return false;
        const HANDLE signal = cancellation ? cancellation->Event() : nullptr;
        if (signal) {
            HANDLE handles[2]{event, signal};
            if (WaitForMultipleObjects(2, handles, FALSE, 2000) != WAIT_OBJECT_0) return false;
        } else if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) return false;
        return !cancellation || !cancellation->Cancelled();
    }
    bool Wait() {
        const auto completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX) return false;
        if (completed < pendingValue) {
            Check(fence->SetEventOnCompletion(pendingValue,event));
            if (!WaitForFenceOrCancel()) return false;
        } else if (cancellation && cancellation->Cancelled()) {
            return false;
        }
        if(FAILED(device12->GetDeviceRemovedReason())) return false;
        pending=false;return true;
    }
    bool Submit() {
        Check(list->Close());ID3D12CommandList* work[]={list.Get()};
        pending=true;pendingValue=0;queue->ExecuteCommandLists(1,work);
        const auto next=++value;Check(queue->Signal(fence.Get(),next));pendingValue=next;return Wait();
    }
    // The allocator, output flags, motion/depth and readback all belong to a
    // bank. Do not reset or overwrite them until that bank's GPU work finishes.
    bool AwaitBank(Bank& bank) {
        if(bank.timeline.ProducerReady(fence->GetCompletedValue())) return true;
        Check(fence->SetEventOnCompletion(bank.timeline.ProducerFenceValue(),event));
        return WaitForFenceOrCancel() &&
               SUCCEEDED(device12->GetDeviceRemovedReason());
    }
    bool SubmitBank(Bank& bank) {
        Check(bank.list->Close());
        ID3D12CommandList* commands[]={bank.list.Get()};
        // A previous presentation can still be sampling this output on D3D11.
        // Wait on the GPU timeline, not by stalling the source-renderer thread.
        if(bank.timeline.PresenterFenceValue())
            Check(queue->Wait(presentFence.Get(),bank.timeline.PresenterFenceValue()));
        queue->ExecuteCommandLists(1,commands);
        const uint64_t done=++value;
        Check(queue->Signal(fence.Get(),done));
        bank.timeline.ProducerSubmitted(done);
        pending=true;pendingValue=done;
        return asyncProducer || Wait();
    }
    bool CheckBank(Bank& bank) {
        if(!bank.timeline.ProducerFenceValue() ||
           !bank.timeline.ProducerReady(fence->GetCompletedValue())) return false;
        if(bank.checked) return bank.valid;
        bank.checked=true;
        if(FlowOnly() || !bank.valid || !bank.generatedCount) return bank.valid;
        void* data=nullptr;
        const D3D12_RANGE read{0,bank.generatedCount*4u};
        if(FAILED(bank.readback->Map(0,&read,&data)) || !data) {
            bank.valid=false;
            if(bank.multiplierRetry) runtime.CompleteMultiplierRetry(bank.generatedCount+1,false);
            return false;
        }
        for(unsigned i=0;i<bank.generatedCount;++i)
            if(static_cast<const unsigned*>(data)[i]!=0) bank.valid=false;
        const D3D12_RANGE noWrite{0,0};
        bank.readback->Unmap(0,&noWrite);
        if(bank.multiplierRetry) runtime.CompleteMultiplierRetry(bank.generatedCount+1,bank.valid);
        return bank.valid;
    }
    void MarkConsumed(uint64_t submittedSerial) {
        if(!asyncProducer) return;
        for(unsigned i=0;i<activeBanks;++i) {
            auto& bank=banks[i];
            if(bank.serial!=submittedSerial) continue;
            // D3D11 has enqueued the texture read. The fence value completes
            // after that read, so D3D12 cannot overwrite it prematurely.
            Check(context4->Signal(presentFence11.Get(),++presentValue));
            bank.timeline.PresenterSubmitted(presentValue);
            break;
        }
    }
    void CheckStartup() const {
        if (cancellation && cancellation->Cancelled())
            throw std::runtime_error("MFG startup cancelled");
    }
    void CreateResources(ID3D11Device1* d,const D3D11_TEXTURE2D_DESC& desc,bool nativeSharedOriginals,unsigned char preset,bool useFlow) {
        CheckStartup();
        flowOnly = useFlow;
        device11=d;sourceW=desc.Width;sourceH=desc.Height;
        w=sourceW;h=sourceH;
        const UINT limit=FlowOnly() ? sourceH : MaxGenerationHeight();
        if(sourceH>limit) {
            h=limit;
            const double scaledWidth=double(sourceW)*double(h)/double(sourceH);
            w=std::max(2u,static_cast<UINT>(std::lround(scaledWidth)) & ~1u);
        }
        format=desc.Format;multiplier=2;
        // Bank allocation is coupled to group resource lifetimes. Unlike the
        // source snapshots, generated resources are reused after N groups.
        // Keep the working v7 default (3), allow 4 for the Live Flow path.
        wchar_t bankSetting[4]{};
        if(GetEnvironmentVariableW(L"MPCVR_MFG_BANKS",bankSetting,_countof(bankSetting)) &&
           bankSetting[1]==L'\0' && bankSetting[0]>=L'2' && bankSetting[0]<=L'4')
            activeBanks=unsigned(bankSetting[0]-L'0');
        Check(device11.As(&device5));
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;Check(device11.As(&dxgi));Check(dxgi->GetAdapter(&adapter));
        Check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device12)));
        CheckStartup();
        D3D12_COMMAND_QUEUE_DESC q{};Check(device12->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
        Check(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
        Check(device12->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&list)));
        Check(device12->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
        Check(device12->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&inputFence)));
        Check(device12->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&presentFence)));
        const auto open11=[&](ID3D12Fence* source,ComPtr<ID3D11Fence>& destination) {
            HANDLE handle=nullptr;
            Check(device12->CreateSharedHandle(source,nullptr,GENERIC_ALL,nullptr,&handle));
            const HRESULT hr=device5->OpenSharedFence(handle,IID_PPV_ARGS(&destination));
            CloseHandle(handle);Check(hr);
        };
        open11(inputFence.Get(),inputFence11);
        open11(presentFence.Get(),presentFence11);
        event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event) throw std::runtime_error("MFG fence event failed");
        const auto ngxFormat=format==DXGI_FORMAT_R10G10B10A2_UNORM?format:DXGI_FORMAT_R8G8B8A8_UNORM;
        if (!FlowOnly()) {
            CheckStartup();
            if (!runtime.Open(device12.Get())) throw std::runtime_error("NGX open failed");
            CheckStartup();
            if (!runtime.Create(list.Get(),w,h,ngxFormat,preset)) throw std::runtime_error("NGX create failed");
        }
        // Submit any recorded NGX work. Cancellation interrupts the CPU wait
        // but the session still owns all resources until Safe() succeeds.
        if(!Submit()) throw std::runtime_error("MFG GPU create timed out");
        // Create one full-resolution snapshot for each outstanding real frame;
        // only NGX-related textures are reduced.  The same snapshot is sampled
        // to downscale the NGX input, avoiding a redundant full-size copy.
        auto nativeDesc=desc;
        nativeDesc.Usage=D3D11_USAGE_DEFAULT;
        nativeDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        nativeDesc.MiscFlags=nativeDesc.CPUAccessFlags=0;
        originalDesc=nativeDesc;
        if(nativeSharedOriginals) {
            // Match the already working Native D3D12 NT-shared BGRA surface
            // contract. Hybrid keeps the original unshared snapshot descriptor.
            originalDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
            originalDesc.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED;
        }
        for(unsigned bankIndex=0;bankIndex<activeBanks;++bankIndex) {
            CheckStartup();
            auto& bank=banks[bankIndex];
            bank.original=NewOriginal();
            bank.real.Create(device12.Get(),d,w,h,ngxFormat,false);
            if (!FlowOnly()) bank.depth.Create(device12.Get(),d,w,h,DXGI_FORMAT_R32_FLOAT,false);
            // NVOFA's flow is copied into a bank-owned texture before NGX
            // reads it. Neither the GPU work nor readback is shared between
            // overlapping frame groups.
            bank.motion.Create(device12.Get(),d,w,h,DXGI_FORMAT_R16G16_FLOAT,false);
            Check(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&bank.allocator)));
            Check(device12->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,
                                               bank.allocator.Get(),nullptr,IID_PPV_ARGS(&bank.list)));
            Check(bank.list->Close());
            if (!FlowOnly()) bank.readback=Buffer(device12.Get(),MaxGenerated*4,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            for(unsigned i=0;i<multiplier-1;++i) {
                CreateOutput(bank,i,ngxFormat);
            }
        }
        if (!FlowOnly()) {
            zero=Buffer(device12.Get(),4,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
            void* data=nullptr;D3D12_RANGE empty{0,0};Check(zero->Map(0,&empty,&data));memset(data,0,4);zero->Unmap(0,nullptr);
        }
        CheckStartup();
        const D3D_FEATURE_LEVEL fl[]={D3D_FEATURE_LEVEL_11_0};D3D_FEATURE_LEVEL chosen{};
        Check(d->CreateDeviceContextState(0,fl,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),&chosen,&state));
        ComPtr<ID3DBlob> code,error;
        Check(edition::CompileFixedShader<MotionShaders,"VS","vs_5_0">(&code,&error));
        Check(d->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
        code.Reset(); error.Reset();
        Check(edition::CompileFixedShader<MotionShaders,"Luma","ps_5_0">(&code,&error));
        Check(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&luma));
        code.Reset(); error.Reset();
        Check(edition::CompileFixedShader<MotionShaders,"Copy","ps_5_0">(&code,&error));
        Check(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&copy));
        code.Reset();
        if (sourceW == w && sourceH == h && w <= 4096 && h <= 4096 &&
            (format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM) &&
            SUCCEEDED((edition::CompileFixedShader<MotionShaders,"NativeColorLuma","ps_5_0">(&code)))) {
            d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&nativePair);
        }
        code.Reset(); error.Reset();
        Check(edition::CompileFixedShader<MotionShaders,"MfgVectors","ps_5_0">(&code,&error));
        Check(d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vectors));
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=48;cb.Usage=D3D11_USAGE_DEFAULT;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Check(d->CreateBuffer(&cb,nullptr,&constants));
        wchar_t letterboxSetting[8]{};
        const auto settingLength = GetEnvironmentVariableW(L"MPCVR_MFG_LETTERBOX", letterboxSetting, _countof(letterboxSetting));
        detectBars = (format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM) &&
            (settingLength != 1 || letterboxSetting[0] != L'0');
        CheckStartup();
        Check(letterbox.Init(d, h));
        letterboxTrace.Init(d);
        for (unsigned i = 0; i < activeBanks; ++i)
            Check(banks[i].activePicture.Create(d, 1, DXGI_FORMAT_R32G32B32A32_SINT));
        allocated=multiplier-1;
    }
    void BindContext(ID3D11DeviceContext1* c) {
        context = c;
        Check(context.As(&context4));
        CDlssOpticalFlow::Options options;
        options.bidirectional = FlowOnly();
        options.cost = false;
        const bool initialized = flow.Init(device11.Get(), c, w, h, options);
        if (FlowOnly() && (!initialized || !flow.Bidirectional() || flow.GridSize()!=4))
            throw std::runtime_error("Full interpolation requires bidirectional 4x4 NVIDIA Optical Flow");
        if (!initialized) throw std::runtime_error("NVIDIA Optical Flow initialization failed");
    }
    void Init(ID3D11Device1* d,ID3D11DeviceContext1* c,const D3D11_TEXTURE2D_DESC& desc,bool nativeSharedOriginals,unsigned char preset, bool useFlow) {
        CreateResources(d, desc, nativeSharedOriginals,preset,useFlow);
        CheckStartup();
        BindContext(c);
    }
    bool Matches(ID3D11Device1* device, const D3D11_TEXTURE2D_DESC& desc) const {
        return device11.Get() == device && sourceW == desc.Width && sourceH == desc.Height && format == desc.Format;
    }
    // RendererLock serializes Capture, this draw and presentation on D3D11.
    // Releasing A marks all phases drawn. Never overwrite a presented phase.
    void DrawFlowGroup(Bank& bank, const FlowField* future) {
        if (!bank.flowPrevious) return;
        // Adjacent vectors describe displacements, not velocities. Only use
        // both auxiliary fields for comparable spans (5%, capped at 1 ms).
        const auto span = bank.flowField.duration;
        const auto tolerance = std::min<int64_t>(span / 20, 10'000);
        const auto matches = [span, tolerance](int64_t other) {
            return span > 0 && other > 0 && std::abs(other - span) <= tolerance;
        };
        const bool extra = future && flowHistorySerial && flowHistorySerial + 1 == bank.serial &&
            flowHistory.mapping == bank.flowField.mapping && matches(flowHistory.duration) && matches(future->duration);
        const bool shareEdges = bank.generatedCount > 1 && interpolator.PrepareEdges(device11.Get());
        for (unsigned i = 0; i < bank.generatedCount; ++i) {
            const auto pass = !shareEdges ? FlowMaskPass::Direct :
                (i == 0 ? FlowMaskPass::Store : FlowMaskPass::Reuse);
            const FlowInput input{&bank.flowField, bank.flowPrevious->view.Get(),
                bank.original->view.Get(), bank.activePicture.view.Get(),
                bank.Phase(i), pass};
            interpolator.Interpolate(context.Get(),input,bank.generated[i].interpolated,
                                     extra ? flowHistory.vectors.read.Get() : nullptr,
                                     extra ? future->vectors.read.Get() : nullptr);
        }
        bank.flowPrevious.reset();
    }

    void QueueFlowGroup(Bank& current) {
        current.flowPrevious = lastOriginal;
        flowLookaheadUntil = 0;
        for (auto& prior : banks) {
            if (!prior.valid || prior.serial != serial || prior.original != lastOriginal ||
                prior.motionCurrent != previous || prior.flowField.mapping != current.flowField.mapping)
                continue;
            DrawFlowGroup(prior,&current.flowField);
            std::swap(flowHistory,prior.flowField);
            flowHistorySerial = prior.serial;
            // Bound speculative preparation even with a stopped stream clock.
            flowLookaheadUntil = GetTickCount64() + std::clamp<int64_t>(
                (prior.motionCurrent - prior.motionPrevious) / 10000 + 5, 1, 60);
            return;
        }
        flowHistorySerial = 0;
    }

    void CreateOutput(Bank& bank, unsigned index, DXGI_FORMAT outputFormat) {
        auto& output = bank.generated[index];
        if (FlowOnly()) {
            if (!output.interpolated.Ensure(device11.Get(),w,h,outputFormat))
                throw std::runtime_error("Optical flow output allocation failed");
            output.srv = output.interpolated.read;
            ComPtr<ID3D11Resource> resource;
            output.srv->GetResource(&resource);
            Check(resource.As(&output.d11));
            return;
        }
        output.Create(device12.Get(),device11.Get(),w,h,outputFormat,true);
        bank.disabled[index]=Buffer(device12.Get(),4,D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    void Reconfigure(unsigned multiple) {
        const unsigned count=multiple-1;
        const auto ngxFormat=format==DXGI_FORMAT_R10G10B10A2_UNORM?format:DXGI_FORMAT_R8G8B8A8_UNORM;
        for(unsigned i=allocated;i<count;++i) {
            for(unsigned bankIndex=0;bankIndex<activeBanks;++bankIndex) {
                CreateOutput(banks[bankIndex],i,ngxFormat);
            }
        }
        // MultiFrameCount can be supplied at Evaluate time. Keep OFA history
        // across per-interval x2/x3 changes; only grow output resource capacity.
        // Manual mode changes/discontinuities explicitly ResetHistory upstream.
        allocated=std::max(allocated,count);multiplier=multiple;
    }
    bool CaptureOnly(ID3D11Texture2D* image,int64_t timestamp,Batch& batch,const DepthInput* depth) {
        // An original-only interval does not own a generated-output bank.
        // The next serial must advance, but an earlier bank's serial, producer
        // resources and completion state remain intact until its GPU work and
        // D3D11 consumer have completed. Capture into an independent snapshot.
        BeginOriginal(image, timestamp);
        fallbackPts = timestamp;
        if (!fallbackOriginal || fallbackOriginal.use_count() != 1)
            fallbackOriginal = NewOriginal();
        context->CopyResource(fallbackOriginal->texture.Get(), image);
        if (depth && depth->captureSource) depth->source.Update(device11.Get(), context.Get(), fallbackOriginal->view.Get(),
            depth->picture, depth->modelSize, timestamp);
        batch={++serial,0,previous,timestamp,fallbackOriginal};
        // Skipping an interpolation interval still invalidates optical-flow
        // history. Do not mistake independent capture for timeline continuity.
        previous=-1;
        previousDepthGeneration.reset();
        lastOriginal.reset();
        depthActive = false;
        flow.Reset();
        return true;
    }
    RECT WorkPicture(const RECT& picture) const {
        const auto x = [this](LONG value) { return LONG(std::lround(double(value) * w / sourceW)); };
        const auto y = [this](LONG value) { return LONG(std::lround(double(value) * h / sourceH)); };
        return {x(picture.left), y(picture.top), x(picture.right), y(picture.bottom)};
    }
    bool EvaluateMfg(Bank& bank, bool hasFlow, bool reset) {
        ID3D12GraphicsCommandList* work=bank.list.Get();
        std::array<ID3D12Resource*,MaxGenerated> out{},flag{};
        // Preserve the individual barrier order; only batch adjacent calls.
        Transitions(work,{
            TransitionBarrier(bank.real.d12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            TransitionBarrier(bank.depth.d12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            TransitionBarrier(bank.motion.d12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)});
        for(unsigned i=0;i<multiplier-1;++i) {
            out[i]=bank.generated[i].d12.Get();flag[i]=bank.disabled[i].Get();
            Transitions(work,{
                TransitionBarrier(out[i],D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                TransitionBarrier(flag[i],D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_DEST)});
            work->CopyBufferRegion(flag[i],0,zero.Get(),0,4);
            Transitions(work,{TransitionBarrier(flag[i],D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS)});
        }
        const auto evaluation=runtime.Evaluate(work,bank.real.d12.Get(),bank.depth.d12.Get(),
                                                bank.motion.d12.Get(),out,flag,multiplier,reset||!hasFlow,backbufferFrameId);
        for(unsigned i=0;i<multiplier-1;++i) {
            Transitions(work,{
                TransitionBarrier(out[i],D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON),
                TransitionBarrier(flag[i],D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE)});
            work->CopyBufferRegion(bank.readback.Get(),i*4,flag[i],0,4);
            Transitions(work,{TransitionBarrier(flag[i],D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS)});
        }
        Transitions(work,{
            TransitionBarrier(bank.real.d12.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON),
            TransitionBarrier(bank.depth.d12.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON),
            TransitionBarrier(bank.motion.d12.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON)});
        if(evaluation==Runtime::Evaluation::Failed) throw std::runtime_error("NGX evaluation failed");
        // A refused multiplier may have recorded earlier phases. Submit the
        // bank normally to retire that work, but queue only its source frame.
        const bool accepted=evaluation==Runtime::Evaluation::Accepted;
        bank.generatedCount=accepted ? multiplier-1 : 0;
        bank.valid=accepted&&hasFlow&&!reset;
        bank.multiplierRetry=bank.valid&&multiplier>1u+runtime.Maximum();
        return accepted;
    }
    bool Generate(ID3D11Texture2D* image,int64_t timestamp,Batch& batch,bool inspectMotion,const DepthInput* depth,
        const FrameGeometry* geometry) {
        motionCorrectionSubmitted = false;
        const bool reset=previous<0||timestamp<=previous||timestamp-previous>2500000;
        depthActive = false;
        if (reset) {
            flow.Reset();
            motionCheck.Reset();
        }
        unsigned bankIndex=unsigned(serial%activeBanks);
        // A CompletedFrame admission can reserve a different idle bank
        // when the preferred round-robin bank is busy. Consume the lease
        // once, and reject it if an intervening Generate/Capture changed
        // the sequence or reassigned that bank. Otherwise keep Golden.
        if (nextBankReservation) {
            const auto choice = *nextBankReservation;
            nextBankReservation.reset();
            if (choice.sessionSerial == serial && choice.index < activeBanks &&
                banks[choice.index].serial == choice.previousBankSerial)
                bankIndex = choice.index;
        }
        auto& bank=banks[bankIndex];
        if(asyncProducer && !bank.timeline.ProducerReady(fence->GetCompletedValue())) {
            // NGX is more than N groups behind. Preserve this real frame
            // immediately rather than stalling the player's source clock.
            ++busyFallbacks;
            return CaptureOnly(image,timestamp,batch,depth);
        }
        if(!AwaitBank(bank)) throw std::runtime_error("MFG: GPU bank reuse timed out");
        if(bank.multiplierRetry) CheckBank(bank);
        bank.multiplierRetry=false;
        bank.checked=false;bank.valid=false;bank.generatedCount=0;
        ComPtr<ID3DDeviceContextState> saved;context->SwapDeviceContextState(state.Get(),&saved);
        struct Restore {ID3D11DeviceContext1* c;ID3DDeviceContextState* old;~Restore(){c->SwapDeviceContextState(old,nullptr);}} restore{context.Get(),saved.Get()};
        // Keep the original at its full resolution while NGX operates on its
        // downscaled copy. This snapshot is retained by the frame queue.
        // Recycle the retired pair's A if the next bank still holds this B.
        if (bank.original.use_count() > 1 && bank.flowPrevious.use_count() == 1)
            bank.original = std::move(bank.flowPrevious);
        bank.flowPrevious.reset();
        // A replay primes history from the exact retained snapshot. Move its
        // texture and view together only after this bank is safe to reuse.
        const bool replay = BeginOriginal(image, timestamp);
        if (replay && timestamp >= 0 && bank.original.use_count() == 1) {
            bank.original.swap(fallbackOriginal);
        } else {
            Capture(bank, image);
        }
        if (depth && depth->captureSource) depth->source.Update(device11.Get(), context.Get(), bank.original->view.Get(),
            depth->picture, depth->modelSize, timestamp);
        context->IASetInputLayout(nullptr);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0);context->RSSetState(nullptr);
        context->OMSetBlendState(nullptr,nullptr,0xffffffff);context->OMSetDepthStencilState(nullptr,0);
        D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};context->RSSetViewports(1,&viewport);
        const RECT workBounds{0, 0, LONG(w), LONG(h)};
        const RECT picture = geometry ? WorkPicture(geometry->picture) : workBounds;
        RECT visible{};
        if (!IntersectRect(&visible, &picture, &workBounds)) visible = workBounds;
        // A clipped presentation rectangle is not evidence of a coded bar.
        const bool maskBars = detectBars && EqualRect(&picture, &visible);
        const bool probeBars = maskBars || (letterboxTrace.Enabled() &&
            (format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM) &&
            EqualRect(&picture, &visible));
        const bool resetPicture = reset || !EqualRect(&visible, &lastPicture);
        lastPicture = visible;
        // SV_Position-based copy must map the *entire* native source into the
        // lower-resolution NGX target, not crop its top-left corner.
        const std::array<int,12> copyParams={int(w),int(h),int(sourceW),int(sourceH),int(flow.GridSize()),int(probeBars) | (maskBars ? 2 : 0),0,0,
            visible.left,visible.top,visible.right,visible.bottom};
        UpdateCopyConstants(copyParams);
        ID3D11Buffer* cb=constants.Get();context->PSSetConstantBuffers(0,1,&cb);
        ID3D11ShaderResourceView* srvs[2]={bank.original->view.Get(),nullptr};context->PSSetShaderResources(0,2,srvs);
        // Keep scaled and 10-bit paths on the original quantize-then-read route.
        ID3D11RenderTargetView* target=bank.real.rtv.Get();
        ID3D11RenderTargetView* outputs[] = {target, flow.FrameTarget()};
        const bool paired = nativePair && outputs[1];
        context->OMSetRenderTargets(paired ? 2 : 1, outputs, nullptr);
        context->PSSetShader(paired ? nativePair.Get() : copy.Get(),nullptr,0);context->Draw(3,0);
        context->OMSetRenderTargets(0,nullptr,nullptr);
        auto* active = letterbox.Draw(context.Get(), bank.real.srv.Get(), bank.activePicture, h, probeBars, resetPicture);
        context->RSSetViewports(1,&viewport);
        if (!paired) {
            srvs[0]=bank.real.srv.Get();context->PSSetShaderResources(0,2,srvs);
            target=flow.FrameTarget();context->OMSetRenderTargets(1,&target,nullptr);
            context->PSSetShader(luma.Get(),nullptr,0);context->Draw(3,0);
        }
        target=nullptr;context->OMSetRenderTargets(0,nullptr,nullptr);srvs[0]=nullptr;context->PSSetShaderResources(0,2,srvs);
        const bool hasFlow=flow.Execute();
        if(flow.LastExecuteFailed()) throw std::runtime_error("NVIDIA Optical Flow execution failed");
        if (inspectMotion && hasFlow) {
            motionCheck.Submit(device11.Get(), context.Get(), flow.ForwardFlow(),
                flow.OutputWidth(), flow.OutputHeight(), timestamp, active, flow.GridSize());
        }
        const FLOAT none[4]={0,0,0,0};
        if(hasFlow) {
            srvs[1] = flow.ForwardFlow();
            if (geometry && geometry->differences && !resetPicture && EqualRect(&picture, &visible)) {
                srvs[1] = motionCorrection.Filter(device11.Get(), context.Get(), flow, active, *geometry, picture, previous, timestamp);
                motionCorrectionSubmitted = srvs[1] != flow.ForwardFlow();
            }
            if (FlowOnly() && !resetPicture && lastOriginal) {
                auto* ab = flow.BackwardFlow();
                if (motionCorrectionSubmitted && geometry) {
                    ab = reverseCorrection.Filter(device11.Get(), context.Get(), flow, active, *geometry,
                        picture, previous, timestamp, MotionCorrection::Direction::PreviousToCurrent);
                }
                if (!interpolator.Capture(device11.Get(),context.Get(),bank.flowField,visible,
                                          srvs[1],ab,active,w,h))
                    throw std::runtime_error("Optical flow interpolation unavailable");
                bank.flowField.duration = timestamp - previous;
                QueueFlowGroup(bank);
            }
            context->PSSetShaderResources(0,2,srvs);
            context->PSSetShaderResources(6,1,&active);
            target=bank.motion.rtv.Get();context->OMSetRenderTargets(1,&target,nullptr);
            context->PSSetShader(vectors.Get(),nullptr,0);context->Draw(3,0);
            ID3D11ShaderResourceView* empty = nullptr;
            context->PSSetShaderResources(6,1,&empty);
        } else context->ClearRenderTargetView(bank.motion.rtv.Get(),none);
        context->OMSetRenderTargets(0,nullptr,nullptr);srvs[1]=nullptr;context->PSSetShaderResources(0,2,srvs);
        bool inputsChanged = false;
        if (!FlowOnly()) {
            using Camera = framegen::DlssCaptureCamera;
            const bool useDepth = depth && depth->applyDepth;
            const RECT depthRect = useDepth ? WorkPicture(depth->picture) : RECT{};
            // Keep a fixed projection even when the current PTS has no usable map.
            // Rotated tensors and subrects need different intrinsics.
            const bool perspective = useDepth && w >= h && depth->modelSize.cx >= depth->modelSize.cy &&
                EqualRect(&depthRect, &workBounds) && depth->source.HasInverseDepth();
            inputsChanged = runtime.SetFrameInputs(perspective, geometry && geometry->colorBuffersHDR);
            if (useDepth && hasFlow && !reset) {
                depthActive = depth->source.DrawEstimate(context.Get(), bank.depth.d11.Get(), bank.depth.rtv.Get(),
                    depthRect, depth->modelSize, timestamp, float(timestamp - previous) / 10000.f, true, active,
                    perspective ? Camera::ReverseZ : std::array<float, 2>{});
            }
            if (!depthActive) {
                const FLOAT flat[4] = {perspective ? Camera::FlatDepth : Camera::Depth, 0, 0, 0};
                context->ClearRenderTargetView(bank.depth.rtv.Get(), flat);
            }
        }
        if (geometry && hasFlow && letterboxTrace.Enabled()) {
            // The depth pass uses its own b0 binding and leaves it bound.
            context->PSSetConstantBuffers(0, 1, &cb);
            letterboxTrace.Submit(context.Get(), previous, timestamp, serial + 1, bankIndex,
                geometry->picture, geometry->crop, geometry->present, visible, {LONG(sourceW), LONG(sourceH)},
                {LONG(w), LONG(h)}, bank.original->view.Get(), flow.ForwardFlow(), bank.motion.srv.Get(),
                bank.real.srv.Get(), letterbox.Candidate(), active);
        }

        const auto inputReady=++inputValue;
        Check(context4->Signal(inputFence11.Get(),inputReady));context->Flush();
        Check(queue->Wait(inputFence.Get(),inputReady));
        Check(bank.allocator->Reset());Check(bank.list->Reset(bank.allocator.Get(),nullptr));
        bool accepted = true;
        if (FlowOnly()) {
            // The producer fence covers the packed field. D3D11-only outputs
            // are ordered with their draws by the immediate context.
            bank.valid = hasFlow && !resetPicture && lastOriginal != nullptr;
            bank.generatedCount = bank.valid ? multiplier-1 : 0;
            bank.SetFlowPhases(geometry ? geometry->flowPhases : std::span<const float>{});
            bank.multiplierRetry = false;
        } else {
            accepted = EvaluateMfg(bank,hasFlow,reset || inputsChanged);
        }
        if(!SubmitBank(bank)) throw std::runtime_error("MFG GPU evaluate timed out");
        if (bank.valid && accepted && bank.generatedCount) {
            vrstartup::Mark(vrstartup::MfgGenerated);
            if (!FlowOnly() && depthActive) vrstartup::Mark(vrstartup::DepthMfg);
        }
        if(!FlowOnly() && bank.valid && depth && depth->applyDepth) depth->source.RecordMfgSubmission(depthActive);
        // The producer no longer waits for D3D12 completion when asynchronous.
        // Only generated surfaces are gated by the completion fence. Originals
        // remain separate snapshots and may be presented independently.
        bank.serial=++serial;
        bank.motionPicture = hasFlow && !reset && geometry ? picture : RECT{};
        bank.motionPrevious = previous;
        bank.motionCurrent = timestamp;
        const bool aligned = depth && geometry && w == sourceW && h == sourceH &&
            EqualRect(&picture, &workBounds) && depth->modelSize.cx == LONG(w) && depth->modelSize.cy == LONG(h);
        bank.depthGeneration = depth ? depth->source.ColorGeneration() : 0;
        bank.phaseEligible = aligned && hasFlow && !resetPicture && previousDepthGeneration == bank.depthGeneration;
        previousDepthGeneration.reset();
        if (accepted && aligned) previousDepthGeneration = bank.depthGeneration;
        batch={serial,bank.valid ? multiplier-1 : 0,previous,timestamp,bank.original};
        lastOriginal = FlowOnly() && accepted ? bank.original : nullptr;
        previous=accepted ? timestamp : -1;
        if(!accepted) depthActive=false;
        return true;
    }
};
struct Session::WarmupJob {
    ComPtr<ID3D11Device1> device;
    D3D11_TEXTURE2D_DESC desc{};
    std::unique_ptr<Impl> result;
    std::wstring failure;
    std::atomic<bool> done{false};
    // A seek can reuse the same warmup. Only retirement cancels this ticket.
    const mpcvr::edition::PlaybackCancellation::Ticket stop =
        std::make_shared<mpcvr::edition::CancellationSignal>();
    bool usesRuntime = false;
    static bool RuntimeRetiring() {
        // NGX ownership is exclusive until the old worker releases its session.
        // Retry on another source frame instead of permanently failing Open().
        std::lock_guard guard(s_retiredWarmupMutex);
        return std::any_of(s_retiredWarmups.begin(), s_retiredWarmups.end(),
            [](const auto& job) { return job->usesRuntime; });
    }
    // Normal paths join. Final renderer teardown may detach after pinning the module.
    std::jthread worker;
};

std::mutex Session::s_retiredWarmupMutex;
std::vector<std::unique_ptr<Session::WarmupJob>> Session::s_retiredWarmups;

void Session::ReapRetiredWarmups() {
    std::lock_guard guard(s_retiredWarmupMutex);
    std::erase_if(s_retiredWarmups, [](const auto& job) {
        return job->done.load(std::memory_order_acquire);
    });
}

void Session::RetireWarmup(std::unique_ptr<WarmupJob> job) {
    if (!job) return;
    if (job->worker.joinable()) job->worker.detach();
    std::lock_guard guard(s_retiredWarmupMutex);
    std::erase_if(s_retiredWarmups, [](const auto& old) {
        return old->done.load(std::memory_order_acquire);
    });
    s_retiredWarmups.emplace_back(std::move(job));
}

Session::Session()=default;
Session::~Session(){FastShutdown();}
__declspec(noinline) void Session::SelectLiveBackend(bool flow, unsigned char preset) {
    if (flow != flowOnly_ || (!flow && preset != preset_)) {
        FastShutdown();
        status_.clear();
    }
    flowOnly_ = flow;
    preset_ = preset;
}

bool Session::PollWarmup(ID3D11Device1* device, ID3D11DeviceContext1* context, ID3D11Texture2D* image)
{
    ReapRetiredWarmups();
    if (failed_) return true;
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    if (impl_ && impl_->Matches(device, desc)) return true;
    if (impl_) Reset();
    if (warmup_) {
        if (!warmup_->done.load(std::memory_order_acquire)) return false;
        auto job = std::move(warmup_);
        if (job->device.Get() == device && job->desc.Width == desc.Width &&
            job->desc.Height == desc.Height && job->desc.Format == desc.Format) {
            try {
                if (!job->result) {
                    status_ = std::move(job->failure);
                    failed_ = true;
                    return true;
                }
                // NVOFA needs the playback immediate context. Bind it on
                // the render thread after background D3D12 initialization.
                vrstartup::Mark(vrstartup::MfgBind);
                job->result->BindContext(context);
                impl_ = std::move(job->result);
                vrstartup::Mark(vrstartup::MfgReady);
                status_ = L"MFG: resources prepared during playback";
            } catch (const std::exception& e) {
                const std::string what = e.what();
                status_.assign(what.begin(), what.end());
                failed_ = true;
            }
            return true;
        }
    }
    if (!flowOnly_ && WarmupJob::RuntimeRetiring()) return false;
    {
        std::lock_guard guard(Impl::retiredMutex);
        std::erase_if(Impl::retired, [](const auto& old) { return old->Safe(); });
        if (!Impl::retired.empty()) return false;
    }
    try {
        vrstartup::Mark(vrstartup::MfgStart);
        auto job = std::make_unique<WarmupJob>();
        job->usesRuntime = !flowOnly_;
        job->device = device;
        job->desc = desc;
        job->worker = std::jthread([pending = job.get(), preset = preset_, useFlow = flowOnly_] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::unique_ptr<Impl> next;
            try {
                next = std::make_unique<Impl>();
                next->cancellation = pending->stop;
                vrstartup::Mark(vrstartup::MfgWorker);
                next->CreateResources(pending->device.Get(), pending->desc, false, preset, useFlow);
                next->cancellation.reset();
                vrstartup::Mark(vrstartup::MfgResources);
                if (!pending->stop->Cancelled()) {
                    pending->result = std::move(next);
                } else if (next && !next->Safe()) {
                    std::lock_guard guard(Impl::retiredMutex);
                    Impl::retired.emplace_back(std::move(next));
                } else {
                    next.reset();
                }
            } catch (const std::exception& e) {
                const std::string what = e.what();
                if (!pending->stop->Cancelled())
                    pending->failure.assign(what.begin(), what.end());
                if (next && !next->Safe()) {
                    std::lock_guard guard(Impl::retiredMutex);
                    Impl::retired.emplace_back(std::move(next));
                }
            }
            next.reset();
            if (SUCCEEDED(com)) CoUninitialize();
            pending->done.store(true, std::memory_order_release);
        });
        warmup_ = std::move(job);
        status_ = L"MFG: preparing resources";
    } catch (const std::exception& e) {
        const std::string what = e.what();
        status_.assign(what.begin(), what.end());
        failed_ = true;
        return true;
    }
    return false;
}
void Session::SetCancellation(mpcvr::edition::PlaybackCancellation::Ticket ticket) {
    cancellation_ = std::move(ticket);
    if (impl_) impl_->cancellation = cancellation_;
}

bool Session::Warmup(ID3D11Device1* device, ID3D11DeviceContext1* context,
    ID3D11Texture2D* image, unsigned multiplier,
    bool nativeSharedOriginals) {
    ReapRetiredWarmups();
    if(failed_ || !device || !context || !image || multiplier<2 || multiplier>MaxMultiplier) return false;
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
    // Do not disturb an already initialized/running session during Pause.
    if(impl_ && impl_->Matches(device, desc)) return true;
    // A changed startup preference may leave background work in flight.
    // Reuse compatible work in preroll before considering a new session.
    if (warmup_) {
        // Preroll runs under RendererLock. Never join unfinished background
        // resource creation here: Stop/Close also needs that lock. Preserve
        // the worker and let PollWarmup() collect it when complete.
        if (!warmup_->done.load(std::memory_order_acquire)) {
            status_ = L"MFG: preparing resources";
            return false;
        }
        warmup_->worker.join();
        if (!nativeSharedOriginals && warmup_->device.Get() == device &&
            warmup_->desc.Width == desc.Width && warmup_->desc.Height == desc.Height &&
            warmup_->desc.Format == desc.Format)
            return PollWarmup(device, context, image) && !failed_;
        warmup_.reset();
    }
    if(impl_) Reset();
    if (!flowOnly_ && WarmupJob::RuntimeRetiring()) return false;
    std::unique_ptr<Impl> next;
    try {
        // A retired session may still own GPU resources. Never stall graph
        // preroll waiting for it: the normal video path remains available.
        {
            std::lock_guard guard(Impl::retiredMutex);
            std::erase_if(Impl::retired,[](const auto& old){return old->Safe();});
            if(!Impl::retired.empty()) {
                status_=L"MFG: previous GPU session still retiring";
                return false;
            }
        }
        next=std::make_unique<Impl>();
        next->cancellation = cancellation_;
        next->Init(device,context,desc,nativeSharedOriginals,preset_,flowOnly_);
        impl_=std::move(next);
        status_=L"MFG: resources prewarmed before playback";
        return true;
    } catch(const std::exception& e) {
        const bool cancelled = cancellation_ && cancellation_->Cancelled();
        const std::string what=e.what();status_=std::wstring(what.begin(),what.end());
        if(next&&!next->runtime.Status().empty()) status_+=L"; "+next->runtime.Status();
        if(next && !next->Safe()) {
            std::lock_guard guard(Impl::retiredMutex);
            Impl::retired.emplace_back(std::move(next));
        }
        Reset();failed_=!cancelled;
        return false;
    }
}
void Session::ResetHistory() {
    if(failed_){Reset();return;}
    if (impl_) {
        impl_->previous = -1;
        impl_->fallbackPts = -1;
        impl_->previousDepthGeneration.reset();
        impl_->lastOriginal.reset();
        impl_->flowLookaheadUntil = 0;
        impl_->flow.Reset();
        impl_->motionCheck.Reset();
        ResetDepthHistory();
    }
}
void Session::ResetDepthHistory() {
    if (impl_) {
        impl_->depthActive = false;
    }
}
void Session::Reset() {
    if(impl_) {
        if(!impl_->Safe()) {
            std::lock_guard guard(Impl::retiredMutex);
            Impl::retired.emplace_back(std::move(impl_));
        } else impl_.reset();
    }
    failed_=false;
}
void Session::FastShutdown() {
    if (warmup_) {
        warmup_->stop->Cancel();
        if (warmup_->done.load(std::memory_order_acquire)) {
            warmup_.reset();
        } else if (PinModuleForBackgroundShutdown()) {
            RetireWarmup(std::move(warmup_));
        } else {
            // If the DLL cannot be pinned, keep the conservative join rather than
            // allow a detached thread to execute code from an unloaded module.
            warmup_.reset();
        }
    }
    if(impl_) {
        if(!impl_->Safe()) {
            std::lock_guard guard(Impl::retiredMutex);
            Impl::retired.emplace_back(std::move(impl_));
        } else impl_.reset();
    }
    failed_=false;
}
bool Session::Generate(ID3D11Device1* device,ID3D11DeviceContext1* context,ID3D11Texture2D* image,
    unsigned multiplier,int64_t timestamp,Batch& batch,
    bool nativeSharedOriginals, bool inspectMotion, const DepthInput* depth, const FrameGeometry* geometry) {
    if(failed_||!image||multiplier<2||multiplier>MaxMultiplier) return false;
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
    if(impl_&&!impl_->Matches(device, desc)) Reset();
    try {
        if(!impl_) {
            ReapRetiredWarmups();
            if (!flowOnly_ && WarmupJob::RuntimeRetiring()) return false;
            {
                std::lock_guard guard(Impl::retiredMutex);
                std::erase_if(Impl::retired,[](const auto& old){return old->Safe();});
                if(!Impl::retired.empty()) {
                    // Seek/resize may retire GPU work which is still in flight.
                    // Let MPC-VR present source frames and retry MFG later;
                    // this is not a permanent runtime failure.
                    status_=L"MFG: finishing the previous GPU/presenter session";
                    return false;
                }
            }
            impl_=std::make_unique<Impl>();
            impl_->cancellation = cancellation_;
            impl_->Init(device,context,desc,nativeSharedOriginals,preset_,flowOnly_);
        }
        const bool continuous = impl_->previous >= 0 && timestamp > impl_->previous &&
            timestamp - impl_->previous <= 2'500'000;
        if (!FlowOnly()) multiplier = impl_->runtime.SelectMultiplier(multiplier, continuous);
        if(impl_->multiplier!=multiplier)impl_->Reconfigure(multiplier);
        const bool ok=impl_->Generate(image,timestamp,batch,inspectMotion,depth,geometry);
        status_=(FlowOnly() ? L"Optical flow x" : L"MFG x")+std::to_wstring(multiplier)+L"; internal "+
            std::to_wstring(impl_->w)+L"x"+std::to_wstring(impl_->h)+
            L" from "+std::to_wstring(impl_->sourceW)+L"x"+std::to_wstring(impl_->sourceH)+
            L"; generated "+std::to_wstring(batch.generated)+L"; "+(FlowOnly() ? L"bidirectional NVOFA" : impl_->runtime.Status());
        if (geometry)
            status_ += impl_->motionCorrectionSubmitted ? L"; motion filter auto" : L"; motion filter bypass";
        return ok;
    }catch(const std::exception& e) {
        const bool cancelled = cancellation_ && cancellation_->Cancelled();
        const std::string what=e.what();status_=std::wstring(what.begin(),what.end());
        if(impl_&&!impl_->runtime.Status().empty()) status_+=L"; "+impl_->runtime.Status();
        Reset();failed_=!cancelled;return false;
    }
}
FlowMotion Session::TakeFlowMotion(int64_t pts) {
    return impl_ ? impl_->motionCheck.Take(impl_->context.Get(), pts) : FlowMotion::Unknown;
}

bool Session::CanReplayOriginal(ID3D11Device1* device, ID3D11Texture2D* next, const OriginalSnapshot& original,
    int64_t pts, const FrameGeometry& geometry) const {
    if (!impl_ || failed_ || !next || pts < 0 || impl_->fallbackPts != pts ||
        impl_->fallbackOriginal.get() != &original) return false;
    D3D11_TEXTURE2D_DESC desc{};
    next->GetDesc(&desc);
    const auto& saved = impl_->fallbackGeometry;
    return impl_->Matches(device, desc) && EqualRect(&saved.picture, &geometry.picture) &&
        EqualRect(&saved.crop, &geometry.crop) && EqualRect(&saved.present, &geometry.present) &&
        saved.colorBuffersHDR == geometry.colorBuffersHDR;
}

bool Session::CaptureOriginal(ID3D11Texture2D* image,int64_t timestamp,Batch& batch,const DepthInput* depth,
    const FrameGeometry& geometry) {
    if(failed_ || !impl_ || !image) return false;
    D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
    if(impl_->sourceW!=desc.Width || impl_->sourceH!=desc.Height || impl_->format!=desc.Format)
        return false;
    try {
        impl_->fallbackGeometry = geometry;
        impl_->fallbackGeometry.differences = nullptr;
        impl_->fallbackGeometry.flowPhases = {};
        return impl_->CaptureOnly(image,timestamp,batch,depth);
    }
    catch(const std::exception& e) {
        const std::string what=e.what();status_=std::wstring(what.begin(),what.end());
        failed_=true;return false;
    }
}
bool Session::UsesDepth() const {
    return impl_ && impl_->depthActive;
}
SIZE Session::InputSize() const {
    return impl_ ? SIZE{LONG(impl_->sourceW), LONG(impl_->sourceH)} : SIZE{};
}
SIZE Session::GeneratedSize() const {
    return impl_ ? SIZE{LONG(impl_->w), LONG(impl_->h)} : SIZE{};
}
std::wstring Session::WorkDescription() const {
    if(!impl_) return {};
    return std::to_wstring(impl_->w)+L"x"+std::to_wstring(impl_->h)+
        L" (source "+std::to_wstring(impl_->sourceW)+L"x"+std::to_wstring(impl_->sourceH)+L"); banks "+
        std::to_wstring(impl_->activeBanks);
}
bool Session::Ready(uint64_t serial,unsigned index) const {
    if(!impl_ || index>=MaxGenerated) return false;
    for(unsigned i=0;i<impl_->activeBanks;++i) {
        auto& bank=impl_->banks[i];
        if(bank.serial!=serial) continue;
        if(index>=bank.generatedCount || index>=impl_->allocated) return false;
        return impl_->CheckBank(bank);
    }
    return false;
}
FrameSurface Session::Frame(uint64_t serial,unsigned index,int64_t current) const {
    if(!impl_)return {};
    for(unsigned i=0;i<impl_->activeBanks;++i) {
        auto& bank=impl_->banks[i];
        if(bank.serial!=serial || (current >= 0 && bank.motionCurrent != current))continue;
        // Original frames are obtained from Batch::original instead; never
        // resolve them through a recyclable bank. This branch is defensive.
        if(index==MaxGenerated)return {};
        // An older bank may contain more generated frames than the current
        // auto-selected multiplier. Address by allocated capacity and serial.
        if(index<impl_->allocated && index<bank.generatedCount) {
            if(!bank.timeline.ProducerReady(impl_->fence->GetCompletedValue()))
                return {nullptr,nullptr,true};
            if(!impl_->CheckBank(bank)) return {};
            if (impl_->FlowOnly() && bank.flowPrevious) {
                // Tail or deadline before C: consume the pair without stalling.
                ComPtr<ID3DDeviceContextState> saved;
                impl_->context->SwapDeviceContextState(impl_->state.Get(),&saved);
                impl_->DrawFlowGroup(bank,nullptr);
                impl_->context->SwapDeviceContextState(saved.Get(),nullptr);
            }
            FrameSurface surface{bank.generated[index].d11.Get(),bank.generated[index].srv.Get()};
            surface.serial = serial;
            // Use the generated index even when the scheduler skips intermediate phases.
            if (bank.phaseEligible) {
                surface.depthPhase = {bank.motion.srv.Get(), bank.activePicture.view.Get(),
                    bank.motionPrevious, bank.motionCurrent, bank.depthGeneration,
                    bank.Phase(index)};
            }
            return surface;
        }
    }
    return {};
}
MotionOverlay Session::OverlayMotion(uint64_t serial, int64_t pts) const {
    if (!impl_ || !serial) return {};
    for (unsigned i = 0; i < impl_->activeBanks; ++i) {
        const auto& bank = impl_->banks[i];
        if (bank.serial == serial && !IsRectEmpty(&bank.motionPicture) &&
            pts > bank.motionPrevious && pts <= bank.motionCurrent &&
            bank.timeline.ProducerReady(impl_->fence->GetCompletedValue()))
            return {bank.motion.srv.Get(), bank.motionPicture, bank.activePicture.view.Get()};
    }
    return {};
}
void Session::MarkConsumed(uint64_t serial) {
    if(impl_ && !failed_) {
        try {impl_->MarkConsumed(serial);}
        catch(...) {failed_=true;}
    }
}
bool Session::AsyncProducer() const {return impl_ ? impl_->asyncProducer : AsyncProducerEnabled();}
std::optional<uint64_t> Session::ReserveNextBankSerial(bool requirePresenterReadComplete,
    std::span<const uint64_t> protectedGroups) const
{
    if (!impl_ || failed_ || !impl_->asyncProducer) return {};
    // This reservation is transient admission state. CompletedAdmissionBlock()
    // discards it on every retry, while Generate() consumes it under the same
    // RendererLock after a successful sample admission.
    impl_->nextBankReservation.reset();
    const auto produced = impl_->fence->GetCompletedValue();
    const auto sampled = impl_->presentFence->GetCompletedValue();
    if (produced == UINT64_MAX || sampled == UINT64_MAX) return {};
    std::array<BankOffer, 4> offers{};
    for (unsigned i = 0; i < impl_->activeBanks; ++i) {
        const auto& bank = impl_->banks[i];
        offers[i] = {bank.serial, bank.timeline.ProducerFenceValue(),
                     bank.timeline.PresenterFenceValue()};
    }
    const auto index = SelectReusableBank(
        std::span<const BankOffer>(offers.data(), impl_->activeBanks), impl_->serial,
        produced, sampled, requirePresenterReadComplete, protectedGroups);
    if (!index) return {};
    const auto& bank = impl_->banks[*index];
    impl_->nextBankReservation = Impl::BankReservation{*index, impl_->serial, bank.serial};
    return bank.serial;
}

void Session::ClearNextBankReservation() {
    if (impl_) impl_->nextBankReservation.reset();
}

bool Session::GenerationPending(uint64_t serial) const {
    if (!impl_ || failed_) return false;
    const auto completed = impl_->fence->GetCompletedValue();
    if (completed == UINT64_MAX) return false;
    for (unsigned i = 0; i < impl_->activeBanks; ++i) {
        const auto& bank = impl_->banks[i];
        if (bank.serial == serial)
            return bank.valid && (!bank.timeline.ProducerReady(completed) ||
                (impl_->FlowOnly() && serial == impl_->serial && bank.flowPrevious &&
                 GetTickCount64() < impl_->flowLookaheadUntil));
    }
    return false;
}

uint64_t Session::BusyFallbacks() const {return impl_ ? impl_->busyFallbacks : 0;}
unsigned Session::BankCount() const {return impl_?impl_->activeBanks:2u;}
unsigned Session::MaxAvailableMultiplier() const {
    return impl_ && !FlowOnly() ? std::min(MaxMultiplier, 1u + impl_->runtime.Maximum()) : MaxMultiplier;
}
}
