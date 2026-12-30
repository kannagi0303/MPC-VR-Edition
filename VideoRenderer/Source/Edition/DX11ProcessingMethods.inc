// SPDX-License-Identifier: GPL-3.0-or-later
// Inside CDX11VideoProcessor processing methods. Keep declaration order; this fragment is not a standalone header.
	bool DepthOverlayEnabled() const;
	bool BlendSourceDepthOverlay(ID3D11Texture2D* image, ID3D11ShaderResourceView* source,
		const CRect& picture, REFERENCE_TIME timestamp);
	void DrawDepthOverlay(ID3D11Texture2D* target, const CRect& picture, REFERENCE_TIME timestamp);
	void DrawDepthView(ID3D11Texture2D* target, const CRect& picture, ID3D11ShaderResourceView* depth,
		SIZE textureSize, const CRect& source, int rotation, bool inverted);
	void DrawSubtitles(ID3D11Texture2D* pRenderTarget, const CRect* picture = nullptr);
	HRESULT Process(ID3D11Texture2D* pRenderTarget, const CRect& srcRect, const CRect& dstRect, bool second, bool allowDlssSR = true, REFERENCE_TIME timestamp = INVALID_TIME, CTex2DRing* processingPostScale = nullptr, bool* overlayInputHandled = nullptr, const Tex2D_t* preparedSource = nullptr);
	void ConfigureJvrProjection(const Settings_t& config);
    bool AdaptiveToneSupported() const;
    void PollLiveColor();
    void PollControlCenter();
    void PublishControlStatus(bool projected, bool wantSr, bool resizing);
    bool PollGenerationSwitch();
    void ApplyLiveRouting(const Settings_t& requested, bool resetMfg);
    void AdvanceLiveDepth(bool wantSr);
    unsigned ReadOsdReplay();
    void PollLiveStatistics();
    void ResetStatisticsLayout();
    bool OptionalColorSupported() const;
    void ResetAdaptiveTone(bool release=false);
    void StartAdaptiveToneShader();
    void PrepareOptionalColorBytecode();
    void PrimeOptionalColorFrames();
    bool AdaptiveToneCaptureAllowed(REFERENCE_TIME pts,bool buffered);
    void PrepareWaitColor(const Tex2D_t& source, const CRect& visible, REFERENCE_TIME pts);
    bool m_waitColorCapture = false;
    void PollAdaptiveTone(REFERENCE_TIME pts, REFERENCE_TIME primeLimit=INVALID_TIME);
    void PrimeAdaptiveToneFrames();
    void ObserveAdaptiveTone(const Tex2D_t& source,const CRect& sample,REFERENCE_TIME pts,bool buffered,bool primed=false);
    void PrepareEarlyAdaptiveTone(const Tex2D_t& source, const CRect& picture,
        REFERENCE_TIME pts, uint64_t epoch, REFERENCE_TIME precedingPts);
    void ConfirmEarlyAdaptiveTone(const Tex2D_t& source, const CRect& picture, REFERENCE_TIME pts);
    void DiscardEarlyAdaptiveTone(REFERENCE_TIME pts, uint64_t epoch);
    float AdaptiveToneWeight(REFERENCE_TIME pts) const;
    bool SourceToneEligible() const;
    bool EarlyOriginalRoute(const CRect& source, const CRect& destination);
    bool EarlyOriginalDomainMatches(const EarlyOriginalImage& image) const;
    bool CanStageOriginal(IMediaSample* sample);
    bool PrepareEarlyOriginal(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch, bool future = false);
    bool PrepareFutureOriginal(IMediaSample* sample, REFERENCE_TIME currentPts, uint64_t epoch);
    void ServiceFutureOriginal(uint64_t epoch);
    void ActivateFutureOriginal(IMediaSample* sample, REFERENCE_TIME pts, uint64_t epoch);
    void DiscardEarlyOriginal(EarlyOriginalImage& image);
    void ServiceEarlyOriginal(REFERENCE_TIME pts, uint64_t epoch);
    void FinishEarlyOriginal();
    void ClearEarlyOriginal(bool release = false);
    const Tex2D_t* ReuseEarlyOriginal(const CRect& source, const CRect& destination,
        REFERENCE_TIME pts, bool second, bool srConsumer = false);
    ID3D11Texture2D* PrepareSourceTone(const Tex2D_t& source, const CRect& picture, REFERENCE_TIME pts, ID3D11Texture2D* directTarget = nullptr);
    float BindAdaptiveTone(REFERENCE_TIME pts);
    void UnbindAdaptiveTone();
    HRESULT DrawAdaptiveTone(const Tex2D_t& source,ID3D11Texture2D* target,const CRect& src,const CRect& dst,REFERENCE_TIME pts,const CRect* mask=nullptr,bool scaled=false);
    bool CopyAdaptiveTonePicture(ID3D11Texture2D* target,const CRect& picture,CRect& visible,CRect& local);
    void DrawAdaptiveToneTarget(ID3D11Texture2D* target,const CRect& picture,REFERENCE_TIME pts);
    void BeginAdaptiveToneLegacy(ID3D11Texture2D* target,const CRect& picture,REFERENCE_TIME pts,bool allowCapture=true);
	bool VideoEnhancementMayStart(bool buffered);
	void ResetSvdLutHistory();
	void ReleaseSvdLut(bool fast = false);
	std::wstring SvdLutStatus() const;
	float BindSvdLutOutputDither(ID3D11Texture2D* target, bool enabled = true);
	HRESULT RenderSvdLutThumbnail(const Tex2D_t& source, ID3D11Texture2D* target, const CRect& sample);
	HRESULT EnsureSvdLutPicture(DXGI_FORMAT format, UINT width, UINT height);
	HRESULT DrawCompletedSvdLut(const CompletedFrame& frame, ID3D11Texture2D* target,
		const CRect& picture, bool geometryChanging);
	void DrawSvdLut(ID3D11Texture2D* target, const CRect& picture, REFERENCE_TIME timestamp,bool allowTemporalCapture=true);
    // No-model fallback, or fused temporal grade + colour enhancement. Cached depth only.
    bool PerceptualEnabled() const;
    HRESULT PreparePerceptualShader(int mode);
    void ResetFarDimmingField(bool release = false);
    ID3D11ShaderResourceView* PrepareFarDimmingField(const Tex2D_t& source,
        const CRect& picture, REFERENCE_TIME pts, const CDepth::Estimate& estimate);
    HRESULT ApplyPerceptual(const Tex2D_t& source, ID3D11Texture2D* target,
        const CRect& area, const CRect& visible, CPoint offset, REFERENCE_TIME pts,
        int mode, ID3D11ShaderResourceView* lut = nullptr,
        std::array<float, 3> tone = {1.0f, 1.0f, 1.0f}, bool useTone = false,
        float blend = 1.0f, bool allowDepth = false, const SceneFrame* scene = nullptr);
    void CaptureSceneDepth(SceneFrame& frame, const Tex2D_t& source, const CRect& visible, REFERENCE_TIME pts);
    HRESULT DrawSceneGrade(const CompletedFrame& frame, ID3D11Texture2D* target,
        const CRect& picture, bool geometryChanging);
    HRESULT DrawCompletedPerceptual(const CompletedFrame& frame, ID3D11Texture2D* target,
        const CRect& picture, bool geometryChanging);
    void DrawPerceptual(ID3D11Texture2D* target, const CRect& picture, REFERENCE_TIME pts);

	// Video Enhancement: asynchronous original-frame LUT analysis.
	void ReleaseSvdLutRawTest(bool fast = false);
	bool StartSvdLutRawTest();
    void PrimeSvdLutForSr();
    void FinishSvdLutSrPrime();
	HRESULT PrepareSvdLutRawResources();
	HRESULT EnsureSvdLutRawPicture(DXGI_FORMAT format, UINT width, UINT height);
	void ResetSvdLutTemporalQueue();
	void PollSvdLutTemporalQueue();
    // Separate capture from composition; source must be the ungraded RGB
    // used for this original, not a completed/generated image.
    bool BeginSvdLutAnalysis(const Tex2D_t& source, const CRect& sample,
        REFERENCE_TIME pts, uint64_t fence, bool allowTemporalCapture);
    void RecordSourceLutReadiness(REFERENCE_TIME pts, uint64_t fence);
    double SourceLutFutureShare(REFERENCE_TIME pts, ID3D11ShaderResourceView* lut) const;
	void PrimeSvdLutTemporalFrames();
	SvdLutRawFrame* QueueSvdLutTemporalFrame(const Tex2D_t& source,
		const CRect& sample, REFERENCE_TIME pts, uint64_t fence);
	ID3D11ShaderResourceView* SvdLutTemporalReadyView(REFERENCE_TIME pts, uint64_t fence,
        REFERENCE_TIME originalPts = INVALID_TIME);
    std::array<float, 3> SvdLutB2ToneForView(REFERENCE_TIME pts, uint64_t fence,
        ID3D11ShaderResourceView* selected);
    void RememberPresentedSvdLutB2(REFERENCE_TIME pts, uint64_t fence);
	ID3D11ShaderResourceView* SvdLutRawViewForFrame(SvdLutRawFrame& frame, REFERENCE_TIME originalPts);
	void PrefetchSvdLutRawFuture(const CompletedFrame& current, bool geometryChanging);
	HRESULT ApplySvdLutRawFrame(const Tex2D_t& source, ID3D11Texture2D* target,
		const CRect& area, const CRect& visible, CPoint offset, REFERENCE_TIME pts, uint64_t fence,
		bool allowTemporalCapture = true, bool allowDepth = false, std::optional<bool> analysisPausedReplay = {});
	HRESULT DrawCompletedSvdLutRaw(const CompletedFrame& frame, ID3D11Texture2D* target,
		const CRect& picture, bool geometryChanging);
	void DrawSvdLutRaw(ID3D11Texture2D* target, const CRect& picture, REFERENCE_TIME pts,bool allowTemporalCapture=true);
	bool CanProjectJvr() const;
	HRESULT PrepareJvrFrame(const CRect& picture, bool second);
	HRESULT ProjectJvr(const Tex2D_t& source, ID3D11Texture2D* target, const CRect& sourceRect, const CRect& picture);
    bool DlssSRSourceAllowed(const CRect* preparedRect = nullptr) const;
	bool CanDlssSRUpscale(const CRect& srcRect, const CRect& dstRect, bool preparedRgb = false);
	Tex2D_t* PrepareDlssSR(const CRect& srcRect, const CRect& dstRect, bool afterMfg);
	Tex2D_t* EvaluateDlssSR(const Tex2D_t& source, Tex2D_t& input, const CRect& sourceRect, REFERENCE_TIME timestamp, float frameTimeMs, bool* overlayInputHandled = nullptr, bool depthPrepared = false,
		const DepthPhase* phase = nullptr);
	Tex2D_t* TryDlssSR(const CRect& srcRect, const CRect& dstRect, bool second, REFERENCE_TIME timestamp, bool* overlayInputHandled, const Tex2D_t* preparedSource);
