// SPDX-License-Identifier: GPL-3.0-or-later
// Inside CDX11VideoProcessor private state. Keep declaration order; this fragment is not a standalone header.
	friend class CMpcVideoRenderer;
    // RendererLock-owned evidence, consumed on the next status heartbeat.
    struct {
        bool tone{}, memory{}, skin{}, lut{}, motion{}, overlay{}, logo{}, badges{};
    } m_statusDraws;
	bool m_ownsWindowPosHook = false;
	bool m_ownsWindowLongHook = false;
	bool m_bInterpolateAt50pct=true;
	std::atomic<unsigned> m_mfgMultiplier{0};
	mfg::DisplayRateGate m_mfgDisplayRate; // RendererLock
    // One logical AI upscaler, routed to exactly one side of MFG. This
    // selector is read under RendererLock by both the source and presenter.
    enum class UpscaleSlot : unsigned { BeforeMfg = 0, AfterMfg = 1 };
    unsigned m_mfgProcessingMode = 0;
    static constexpr auto MfgOriginalProtection = mfg::OriginalFrameProtection::Prefer;
    unsigned m_mfgOriginalsReplaced = 0; // RendererLock
    bool UpscaleAt(UpscaleSlot slot) const {
        return m_mfgProcessingMode == static_cast<unsigned>(slot);
    }
	// Requested UI multiplier is independent of the display-budgeted effective multiplier.
	std::atomic<unsigned> m_mfgEffectiveMultiplier{0};
	unsigned m_mfgTargetSlots = 0;
	unsigned m_mfgBudgetCandidate = 0;
	unsigned m_mfgBudgetStreak = 0;
	// Auto needs the *actual* interval PTS, including x1 fallback intervals.
	// Kept independent of Session so reducing to x1 does not lose cadence phase.
	int64_t m_mfgAutoEpoch = -1;
	int64_t m_mfgAutoLastPts = -1;
	mfg::PreviewTiming m_mfgRepeatTiming;
    mfg::MotionTimeline m_motionTimeline;
    mfg::CadencePreview m_cadencePreview;
    struct CadenceSample {
        mfg::CadenceReadback readback;
        mfg::CadencePreview::Original analysis;
        REFERENCE_TIME pts = -1;
        uintptr_t identity = 0;
        uint64_t differenceTicket = 0;
        bool mapped = false;
    };
    // Previous, current, four future samples and the producer awaiting admission.
    std::array<CadenceSample, mfg::DecodedFrameDifference::PreviewCount> m_cadenceSamples{};
    size_t m_cadenceNext = 0;
    uint64_t m_cadenceEpoch = 0, m_cadenceSerial = 0;
    RECT m_cadenceRect{};
    void StageCadenceSample(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch);
    void PrepareCadencePreview(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch);
    mpcvr::exit_timing::MemberBoundary m_afterMfg{nullptr, "member.mfg.done"};
	mfg::Session m_mfg;
    mpcvr::exit_timing::MemberBoundary m_beforeMfg{nullptr, "member.mfg.begin"};
	bool m_startupHasPicture = false;
	// RendererLock. Queueing a picture is not evidence of a successful Present.
	bool m_startupPresented = false;
	bool m_srPrimeAttempted = false;
    bool m_liveSrPreparation = false;
    bool m_liveMfgPreparation = false;
	bool CanPrimeSr(REFERENCE_TIME sourceTime);
	void CancelStartupPrime();
	bool m_extendedStartupPending = false;
    bool m_optionalToneTurn = true; // FA-02: fair optional prime order
	mfg::DecodedFrameDifference m_mfgDecodedDifference;
    // RendererLock. Producer cuts may arrive ahead of older post-SR draws.
    std::deque<REFERENCE_TIME> m_postSrCuts;
	std::atomic<unsigned> m_mfgPendingRepeats{0};
    // RendererLock. After replacing B, C is mandatory even if classified as a repeat.
    REFERENCE_TIME m_reconstructionEnd = -1;
	bool m_useDepthSr = false;
	bool m_useDepthMfg = false;
	bool m_showMfgMotion = false;
	bool UsesDepthSr() const { return m_useDepthSr && m_iVPSuperRes == SUPERRES_DLSS_SR; }
	bool MfgSourceMeetsDisplayRate() const;
	bool UsesDepthMfg() const { return m_useDepthMfg && m_mfgMultiplier && !MfgSourceMeetsDisplayRate(); }
	bool m_showDepthOverlay = false;
	bool m_depth3DPreview = false;
	bool MfgDepthSourceEligible() const;
	bool m_mfgLowMotionEnabled = false;
	bool m_mfgLowMotionActive = false;
	unsigned m_mfgLowMotionStreak = 0;
	unsigned m_mfgQuietFlowCredit = 0;
	int64_t m_mfgQuietFlowPts = -1;
	uint64_t m_mfgLowMotionVetoes = 0;
	uint64_t m_mfgLowMotionSaved = 0;
	bool m_mfgRepeatHold = false;
	uint64_t m_mfgRepeatsBypassed = 0;
	std::shared_ptr<mfg::OriginalSnapshot> m_mfgOriginalPrime;
	void ResetMfgFrameAnalysis(bool keepOriginalPrime = false);
	bool MfgFrameAnalysisEligible() const;
	std::wstring MfgFrameAnalysisStatus() const;
	mfg::FrameQueue m_mfgQueue; // v7 A/B rollback
	mfg::LiveFlowGroups m_mfgLiveFlowGroups;
	std::mutex m_mfgQueueLock;
	// Adaptive source read-ahead is independent of presentation PTS.
	// Only the source-processing thread trains this estimator.
	std::mutex m_mfgPacingLock;
	mfg::AdaptiveLookahead m_mfgPacing; // v7 A/B rollback
	mfg::LiveFlowGroupPacing m_mfgGroupPacing;
	std::atomic<int64_t> m_mfgExtraAheadTicks{0}; // 100-ns DirectShow ticks
	std::atomic<int64_t> m_mfgReadyLeadUs{0};
	std::atomic<uint64_t> m_mfgReadyLate{0};
    // Presenter-only estimator; StopMfg joins its thread before resetting.
    mfg::DisplaySubmitPacing m_mfgDisplayPacing;
    std::atomic<int64_t> m_mfgDisplayLeadUs{0};
    std::atomic<int64_t> m_mfgDisplayLastLateUs{0};
    std::atomic<int64_t> m_mfgDisplayP95NeedUs{0};
    std::atomic<unsigned> m_mfgDisplaySamples{0};
	std::atomic<uint64_t> m_mfgPresentedLateReal{0},m_mfgPresentedLateGenerated{0};
    // Stage 3: draw video into an independent D3D11 surface ahead of its PTS.
    // The presenter alone owns this state; StopMfg joins the thread before
    // releasing it. The source/NGX bank is consumed after the early GPU draw.
    std::optional<mfg::QueuedFrame> m_mfgPreparedFrame;
    CComPtr<ID3D11Texture2D> m_mfgPreparedTexture;
    D3D11_TEXTURE2D_DESC m_mfgPreparedDesc{};
    bool m_mfgPreparationBroken = false;
    std::atomic<unsigned> m_mfgPreparedOriginalPending{0};
    std::atomic<uint64_t> m_mfgPrepareCount{0}, m_mfgPrepareFallbacks{0};
    std::atomic<int64_t> m_mfgPrepareLeadUs{0};
    std::atomic<int64_t> m_mfgPrepareLastDrawUs{0},m_mfgPrepareReadyMarginUs{0};
	framegen::PresentationThread m_mfgThread;
	// Present counters are written by the MFG presenter thread and read by the
	// regular statistics/COM paths. Keep reads race-free.
	std::atomic<unsigned> m_mfgSkipped{0};
	std::atomic<uint64_t> m_mfgGeneratedPresents{0},m_mfgRealPresents{0},m_mfgFallbackPresents{0};
	std::mutex m_mfgRateLock;
	int64_t m_mfgRateTick=0;
	uint64_t m_mfgRateReal=0,m_mfgRateGenerated=0,m_mfgRateFallback=0;
	unsigned m_mfgRateSkipped=0;
	double m_mfgActualFps=0.0,m_mfgSkippedPerSec=0.0,m_mfgFallbackFps=0.0;
	// Present() success counts do not mean the display actually scanned out that image.
	// DXGI GetFrameStatistics is sampled separately, and is explicitly advisory.
	bool m_mfgDxgiHasBaseline=false,m_mfgDxgiAvailable=false;
	unsigned m_mfgDxgiLastPresentCount=0;
	double m_mfgDxgiDisplayFps=0.0;
	// [MFG-B10 | 2026-11-24 23:56 +08:00] Statistics only, protected by m_mfgRateLock.
	const wchar_t* m_mfgDxgiStatus = L"baseline";
	std::atomic<uint64_t> m_mfgGpuNotReady{0};
	std::atomic<uint64_t> m_mfgDroppedOnAdd{0},m_mfgDroppedDue{0},m_mfgDroppedInvalid{0};
	std::atomic<bool> m_mfgPresentFailed{false};
	// Account for missing frames caused by deadlines and reused resource banks.
	std::atomic<unsigned> m_mfgLostReal{0},m_mfgLostGenerated{0};
	// Optional SDR fast path: source-size RGB after chroma/CSC, before image upscale.
	Tex2D_t m_mfgNativeInput;
	bool m_mfgInputModeKnown=false;
	bool m_mfgLastNativeInput=false;
    bool m_mfgLastPostVsrInput=false;
    // Independent VP cache domain and identity. Zero denotes no post-VSR
    // in a completed batch; each reset invalidates its old VP identity.
    UINT m_mfgPostVsrDecodedWidth=0, m_mfgPostVsrDecodedHeight=0, m_mfgPostVsrExFmt=0;
    uint64_t m_mfgPostVsrGeneration=0;
    // The decoded-source CSC owns ProcAmp; changing it must not retire the post-VSR route.
    std::optional<std::array<LONG, 4>> m_mfgPreVsrProcAmp;
    bool m_mfgLastVideoOnlyInput = false;
    std::optional<bool> m_mfgLastSourceColorFinal; // FA-03A: no pair across colour routing changes
    bool m_mfgLastToneBeforeUpscale=false; // FA-03B: distinguish native SR input from post-SR tone
    // RendererLock-owned bridge, only during a failed legacy MFG handoff.
    bool m_mfgLegacyFallbackActive=false;
    bool RetireLegacyMfgForFallback();
    std::optional<HRESULT> QueueLegacyMfgFallback(ID3D11Texture2D* image,
        REFERENCE_TIME timestamp, bool projected);
	bool QueueMfg(ID3D11Texture2D* image, REFERENCE_TIME timestamp, bool& overlayInputHandled,
		bool nativeInput, bool postVsrInput, bool videoOnlyInput = false, bool projected = false);
	bool PresentMfg();
	bool NextMfg(int64_t& deadline);
	void StopMfg(bool release=true, bool fastShutdown=false, bool preserveLegacyRoute=false);
    // Settings changes run under RendererLock. Retire the old timeline and
    // present its independent ORIGINAL snapshots before moving the upscaler.
    void SwitchMfgUpscaleSlot(unsigned requestedMode);
    // Coalesce window size changes before resizing the swap chain.
    bool m_resizePending = false;
    CRect m_resizeTarget;
    ULONGLONG m_resizeLastChangeTick = 0;
    ULONGLONG m_completedGeometryTick = 0;
    // [MFG-B08 | 2026-11-24 17:28 +08:00] Real resize arms a dormant safety
    // net, not a forced-retirement mode. Each bank-pressure attempt must pass
    // the normal-compose / low-ready gate; keep it available for delayed drain.
    // Cleared by ClearCompletedFrames on Seek/Flush/NewSegment.
    std::atomic<bool> m_completedResizeRecovery{false};
    uint64_t m_completedResizeEarlyDrops = 0; // per completed timeline; diagnostic only
    HANDLE m_completedPresentWaitable = nullptr;
    bool m_completedPresentPermit = false;
    HRESULT CreateEditionWindowedSwapChain(DXGI_SWAP_CHAIN_DESC1& desc);
    bool TryCompletedPresentPermit();
    void InvalidateCompletedBackBuffer(bool externalPresent = false);
    UINT EditionSwapChainFlags() const;
    HRESULT ApplyPendingWindowResize(bool settle = true);
    void DiscardMfgPreparedFrame();
    void UpdateProcessingResolution();
    CRect ProcessingRect() const;
    CRect PictureForPlayback(bool projected) const;
    CRect ProcessingSourceRect(bool projected) const;
    CSize m_processingSize{0, 0};
    Tex2D_t m_processingTexture;
    CTex2DRing m_processingPostScale;
    Tex2D_t m_completedResizeTexture;

	HRESULT CompositeMfg(const mfg::FrameSurface& surface, const mfg::QueuedFrame& frame);
    HRESULT RenderMfgVideo(const mfg::FrameSurface& surface, bool nativeInput, ID3D11Texture2D* target,
                           REFERENCE_TIME timestamp, const CRect& targetPicture, bool videoOnlyInput,
                           bool bypassUpscale = false, bool projected = false,
                           std::optional<uint64_t> postVsrGeneration = {}, bool originalInTarget = false);
    HRESULT PresentEditionFrame(bool scheduled);
    HRESULT FinishMfgPresent(ID3D11Texture2D* preparedVideo, REFERENCE_TIME timestamp, uint64_t serial,
                             bool completed = false, const CRect* pictureOverride = nullptr,
                             bool svdLutHandled = false, bool alreadyComposited = false,bool original = true);
    void DrawMfgPresentOverlays(ID3D11Texture2D* target, const CRect& picture, REFERENCE_TIME timestamp, uint64_t serial);
    // Analysis is owned by originals. The display queue retains only the
    // immutable grade and low-resolution depth snapshots after the first draw.
    struct SceneGrade {
        CComPtr<ID3D11ShaderResourceView> lut;
        std::array<float,3> tone{};
        edition::adaptive_tone::Curve curve = edition::adaptive_tone::Identity();
        bool active = false, sealed = false;
        REFERENCE_TIME start = -1, nextSample = -1;
        edition::SceneLut samples;
        edition::adaptive_tone::Shot learner;
    };
    struct SceneSnapshot {
        ULONGLONG lastCaptureTick = 0;
        CComPtr<ID3D11Texture2D> texture;
        CComPtr<ID3D11ShaderResourceView> view;
        D3D11_TEXTURE2D_DESC desc{};
    };
    struct SceneFrame {
        REFERENCE_TIME pts = -1;
        std::shared_ptr<SceneSnapshot> depth, farMask;
        bool rotated = false;
        std::shared_ptr<SceneGrade> grade;
    };
    struct SceneAnalysis {
        using Observation = edition::adaptive_tone::Observation;
        using Signature = std::array<float, 8 * 8 * 3>;
        struct Probe {
            std::shared_ptr<SceneFrame> frame;
            std::optional<Observation> observation;
            bool wantsLut = false;
        };
        // Pool ownership alone means no queued original or generated frame is using it.
        std::vector<std::shared_ptr<SceneSnapshot>> snapshots;
        std::deque<Probe> pending;
        std::optional<std::pair<REFERENCE_TIME, Observation>> observed;
        REFERENCE_TIME waitOriginal = -1;
        bool staging = false;
        std::shared_ptr<SceneGrade> current;
        std::shared_ptr<SceneFrame> previousOriginal;
        Signature previous{}, anchor{};
        std::optional<Observation> previousTone;
        REFERENCE_TIME last = -1, changed = -1;
        bool signatureReady = false;
    } m_sceneAnalysis;
    void AdvanceSceneAnalysis(REFERENCE_TIME deadline = -1);
    void SealSceneGrade(SceneGrade& grade);
    bool SceneNeedsLut(REFERENCE_TIME pts, const SceneAnalysis::Signature& signature) const;
    void StageSceneOriginal(const Tex2D_t& source, const CRect& visible, REFERENCE_TIME pts);
    struct CompletedFrame {
        Tex2D_t image;
        CRect picture;
        REFERENCE_TIME pts = 0, end = 0, due = 0;
        uint64_t serial = 0, fence = 0, backBufferReadFence = 0;
        unsigned phase = mfg::MaxGenerated;
        bool mfg = false;
        bool videoOnly = false;
        bool projected = false;
        bool srHandoff = false; // Only the original that consumed a pending Play first job.
        bool presentRetried = false;
        bool provisional = false;
        REFERENCE_TIME retainedPts = -1;
        // Bypass legacy presenter analysis for both baked and deferred frames.
        std::shared_ptr<SceneFrame> sceneFrame;
        bool sourceColorFinal = false;
        // One-shot decoded comparison, consumed by QueueMfg on a retained sample.
        std::optional<mfg::FrameDifference> decodedDifference;
        uint64_t differenceTicket = 0;
        double decodedMean = -1;
    };
    struct CompletedBatch {
        CompletedFrame target;
        std::vector<mfg::QueuedFrame> phases;
        bool videoOnlyInput = false;
        uint64_t postVsrGeneration = 0;
        uint64_t capturedTargetSerial = 0;
    };
    static constexpr REFERENCE_TIME CompletedLead = 2 * UNITS;
    static constexpr REFERENCE_TIME CompletedStartupLead = UNITS / 4;
    std::optional<REFERENCE_TIME> m_srHandoffDue;
    framegen::PresentationThread m_completedPresenter;
    bool m_fastShutdown = false;
    mfg::LiveFlowGroups m_completedGroups;
    mfg::DisplaySubmitPacing m_completedDisplayPacing;
    edition::CompletedPresentFairness m_completedPresentFairness;
    std::deque<CompletedFrame> m_completedFrames;
    struct CompletedBackBuffer {
        uint64_t frameFence = 0;
        CRect picture = CRect(0, 0, 0, 0);
        bool drawn = false;
        // Actual grade state of the cached pre-draw, not a later attempt.
        bool graded = false;
        // DXGI_PRESENT_DO_NOT_WAIT can reject a fully composed back buffer.
        // These are non-owning identity fields: never retain a COM reference
        // across ResizeBuffers. InvalidateCompletedBackBuffer clears them.
        bool busyRetryReady = false;
        ID3D11Texture2D* busyRetryBuffer = nullptr;
    };
    CompletedBackBuffer m_completedBackBuffer;
    std::vector<CompletedFrame> m_completedFree;
    std::optional<CompletedFrame> m_completedLast;
    std::optional<CompletedFrame> m_completedTarget;
    std::deque<CompletedBatch> m_completedBatches;
    CComPtr<ID3D11DeviceContext4> m_completedContext;
    CComPtr<ID3D11Fence> m_completedFence;
    CComPtr<IDXGIAdapter3> m_completedAdapter;
    uint64_t m_completedFenceValue = 0, m_completedByteLimit = 0;
    ULONGLONG m_completedBudgetTick = 0;
    ULONGLONG m_completedBufferStatsTick = 0;
	bool m_showEditionDetails = false;
	unsigned m_editionStatisticsRun = 0;
	unsigned m_editionOriginalDropsBase = 0;
	std::optional<unsigned> m_completedBufferPercent;
	edition::BufferLowWatermark m_completedBufferLow;
	edition::PreDrawWindow m_completedPreDraw;
	struct VsrStatistics {
		CSize input{0, 0}, output{0, 0};
		ULONGLONG tick = 0;
		bool afterMfg = false;
	} m_editionVsr;
	void RecordEditionVsr(const CRect& input, const CRect& output, bool afterMfg);
    std::wstring m_completedBufferStats;
    struct CompletedStatsDrops {
        unsigned ngxLate = 0, composeLate = 0, presentLate = 0, budget = 0, other = 0;
    } m_completedStatsDrops;
    struct OriginalRecovery {
        REFERENCE_TIME lastPts = -1, firstLate = 0;
        unsigned streak = 0, skipped = 0, overlapped = 0;
    } m_originalRecovery;
    bool PlainOriginalPlayback() const;
    bool SkipOverdueOriginal(REFERENCE_TIME pts, bool discontinuity);
    DXGI_QUERY_VIDEO_MEMORY_INFO m_completedMemoryInfo{};
    bool m_completedBudgetKnown = false;
    bool m_completingSample = false, m_completedFailed = false;
    bool CanBufferCompletedSample() const;
    bool CompletedFramesPending() const;
    bool SkipCompletedRepeat(REFERENCE_TIME pts);
    bool ExtendCompletedOriginal(REFERENCE_TIME pts);
    bool TryBridgeOriginal(REFERENCE_TIME pts, REFERENCE_TIME period, double hz, unsigned limit,
        mfg::FrameDifference difference, const mfg::DifferenceSummary& summary);
    bool LegacyFramesPending();
    const char* CompletedAdmissionBlock(REFERENCE_TIME due, std::optional<uint64_t>& deferredFrameFence,
                                        REFERENCE_TIME reserved = 0);
    const char* CompletedOverlapBlock(REFERENCE_TIME stream, REFERENCE_TIME margin, uint64_t completed,
                                      uint64_t committed, uint64_t nextFrameBytes) const;
    struct CompletedPoolUsage {
        uint64_t active = 0;
        uint64_t gpuPending = 0;
        uint64_t reusable = 0;
        uint64_t Committed() const { return active + gpuPending; }
        uint64_t Retained() const { return Committed() + reusable; }
    };
    CompletedPoolUsage GetCompletedPoolUsage(uint64_t completed) const;
    uint64_t PendingGeneratedBytes() const;
    void RefreshCompletedMemoryBudget(uint64_t completed);
    HRESULT RenderCompletedSample(IMediaSample* sample);
    HRESULT PrepareCompletedTarget();
    HRESULT AcquireCompletedTarget(const D3D11_TEXTURE2D_DESC& desc, CompletedFrame& target);
    void RecycleCompletedFrame(CompletedFrame&& frame);
    bool QueueCompletedFrame(CompletedFrame&& frame);
    bool PrepareCompletedBatch(REFERENCE_TIME stream, bool originalPriority = false);
    bool CompletedFairProducerCanvas() const;
    bool TryServiceCompletedProducer();
    bool NextCompletedFrame(int64_t& deadline);
    bool PresentCompletedFrame();
    REFERENCE_TIME CompletedSubmitLead();
    REFERENCE_TIME CompletedBackBufferLead(const CompletedFrame& frame, REFERENCE_TIME submitLead) const;
    bool PrepareCompletedBackBuffer(CompletedFrame& frame);
    bool CompletedGeometryChanging() const;
    HRESULT DrawCompletedBackBuffer(const CompletedFrame& frame, ID3D11Texture2D* target,
                                    const CRect& picture, bool geometryChanging, bool scheduled);
    HRESULT DrawCompletedVideo(const CompletedFrame& frame, ID3D11Texture2D* target, const CRect& picture,
                               bool geometryChanging = false, const CRect* targetBounds = nullptr, bool toneOnSimple = false);
	const Tex2D_t* PrepareDepth3DPreview(const CompletedFrame& frame, const CRect& sourceRect);
	bool EnsureDepth3DMeshResources();
    HRESULT PresentCompletedVideo(const CompletedFrame& frame, bool scheduled = false, uint64_t* preparedReadFence = nullptr);
    void ClearCompletedFrames(bool release);
    struct CompletedBufferTime {
        REFERENCE_TIME ready = 0;
        REFERENCE_TIME queued = 0;
        size_t readyFrames = 0;
        size_t queuedFrames = 0;
        uint64_t fence = UINT64_MAX;
        unsigned nonIncreasing = 0;
    };
    CompletedBufferTime GetCompletedBufferTime(REFERENCE_TIME stream) const;
    std::wstring CompletedBufferInfo();
    void DrawMfgMotion(ID3D11Texture2D* target, uint64_t serial, REFERENCE_TIME pts, const CRect& picture);
    HRESULT EnsureMfgPreparedTexture(ID3D11Texture2D* referenceBackBuffer);
    bool MfgPostUpscaleRequested() const;
    bool EnsureMfgPostVsr();
    void ResetMfgPostVsr();

    std::atomic<bool> m_showFeatureStatus{true};
    std::atomic<unsigned> m_badgePosition{1};
    std::atomic<bool> m_showStartupLogo{true};
    struct MarkResources {
        CComPtr<ID3D11ShaderResourceView> mask;
        CComPtr<ID3D11PixelShader> shader;
        CComPtr<ID3D11Buffer> constants;
        CComPtr<ID3D11SamplerState> sampler;
        bool failed = false;
    } m_startupMark, m_badgeMark;
    struct BadgeBackdrop {
        CComPtr<ID3D11Texture2D> texture;
        CComPtr<ID3D11ShaderResourceView> view;
        CComPtr<ID3D11PixelShader> meter;
        CComPtr<ID3D11RenderTargetView> exposureTarget[2];
        CComPtr<ID3D11ShaderResourceView> exposureView[2];
        unsigned current = 0, corner = 0;
        uint64_t pageStart = 0, sampleMs = 0;
        UINT width=0, height=0;
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    } m_badgeBackdrop;
    void UpdateBadgeExposure(const edition::osd::Page& page, uint64_t elapsed, float peak);
    unsigned m_startupMarkRun = ~0u;
    uint64_t m_startupMarkStart = 0;
    bool m_startupMarkDone = true;
    bool CreateMark(MarkResources& mark, bool badges);
    LONG DrawMark(ID3D11Texture2D* target, uint64_t elapsed, const edition::osd::Page* page);
    LONG DrawStartupMark(ID3D11Texture2D* target, unsigned run, uint64_t now);
    std::mutex m_featureStatusMutex;
    edition::osd::Sequence m_badgeSequence;
    EditionAudio::Reader m_audioBadgeReader;
    unsigned m_osdReplay = 0;
    unsigned m_featureStatusOsdRun = ~0u;
    unsigned m_markPlaybackRun = 0;
    uint64_t m_markTick = 0, m_markTime = 0;
    void PlanPlaybackBadges();
    LONG DrawFeatureStatus(ID3D11Texture2D* target);
    LONG m_statsFeatureOffset = 0;
    // Rate-limit Statistics text formatting; drawing stays in the existing OSD pass.
    std::wstring m_cachedStatisticsText;
    uint64_t m_cachedStatisticsEpoch = 0;
    edition::visual::Timeline m_visualTimeline;
    // Non-owning, scoped to the existing Completed Presenter call under RendererLock.
    const edition::visual::PresentClock* m_visualPresentClock = nullptr;
    std::vector<edition::visual::PixelRect> m_visualRaster, m_visualUploadedRaster;
    // Reuse the native colour geometry shader / vertex upload implementation.
    // One opaque triangle-list batch; no new shader compilation or query.
    class VisualTimelineGeometry final : public CD3D11Dots {
    protected:
        bool CheckNumPoints(UINT n) override { return n != 0 && n % 3 == 0; }
        void DrawPrimitive() override {
            m_pDeviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_pDeviceContext->Draw(static_cast<UINT>(m_Vertices.size()), 0);
        }
    public:
        bool Initialized() const noexcept { return m_pDevice && m_pDeviceContext && m_pInputLayout && m_pVertexShader && m_pPixelShader; }
        void Rect(LONG l, LONG t, LONG r, LONG b, D3DCOLOR color) {
            if (r <= l || b <= t) return;
            POINT points[] = {{l,t},{r,b},{l,b},{l,t},{r,t},{r,b}};
            AddPoints(points, 6, color);
        }
    } m_visualGeometry;
    SIZE m_visualGeometrySize{};
    CRect m_visualLayout{};
    LONG m_visualLine = 0;
    bool m_visualGeometryValid = false, m_visualGeometryDirty = true;
    ULONGLONG m_cachedStatisticsTick = 0;
    unsigned m_cachedStatisticsRun = 0;
    // Owned by this renderer, never a thread with static-DLL lifetime.
    std::unique_ptr<edition::GpuLoadSampler> m_gpuLoadSampler;

