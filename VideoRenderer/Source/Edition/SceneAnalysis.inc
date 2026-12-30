// SPDX-License-Identifier: GPL-3.0-or-later
// Included in DX11AdaptiveTone.cpp. All accesses are under the renderer lock.
// GPU/worker completions can arrive out of order. Only confirmed original PTS
// advance the analysis, never speculative captures or generated phases.
namespace {
constexpr REFERENCE_TIME SceneSampleSpacing = 1'600'000; // 160 ms, ~4 frames at 24p
constexpr REFERENCE_TIME SceneAnalysisLimit = 18'500'000;
bool SceneBoundary(const float* a, const float* b)
{
    return svdlut::temporal::OriginalFrameCut({nullptr, a}, {nullptr, b});
}
}

bool CDX11VideoProcessor::SceneNeedsLut(REFERENCE_TIME pts,
    const SceneAnalysis::Signature& signature) const
{
    const auto& s = m_sceneAnalysis;
    if (!s.staging || !s.current || !s.signatureReady || s.last < 0 || pts <= s.last ||
        pts - s.last > UNITS / 4 || SceneBoundary(s.previous.data(), signature.data()) ||
        s.changed >= 0 || !m_depth.SameColorScene(s.last, pts)) return true;
    return !s.current->sealed && !s.current->samples.Locked() && pts >= s.current->nextSample;
}

void CDX11VideoProcessor::SealSceneGrade(SceneGrade& grade)
{
    if (grade.samples.Locked() || grade.sealed) return;
    grade.samples.Lock();
    if (!grade.samples.selected) return;
    auto view = svdlut::CreateParametersView(m_pDevice, *grade.samples.selected);
    if (view) {
        grade.lut = view.Get();
        grade.tone = grade.samples.tone;
    }
}

void CDX11VideoProcessor::AdvanceSceneAnalysis(REFERENCE_TIME deadline)
{
    auto& s = m_sceneAnalysis;
    auto& b = m_svdLutRawTest;
    const bool presenting = deadline >= 0;
    if (s.observed) {
        for (auto& p : s.pending) {
            if (p.frame->pts == s.observed->first) {
                p.observation = s.observed->second;
                break;
            }
        }
        s.observed.reset();
    }
    while (!s.pending.empty()) {
        auto& p = s.pending.front();
        const auto pts = p.frame->pts;
        if (presenting && pts > deadline) break;
        const auto it = std::find_if(b.frames.begin(), b.frames.end(), [pts](const auto& f) {
            return f.fence == 0 && f.pts == pts;
        });
        const bool ready = p.wantsLut && it != b.frames.end() && it->signatureReady;
        // Wait in metadata only, bounded well below the 16-entry thumbnail ring.
        // A presentation deadline always wins, including a short final scene.
        const bool awaitingTone = m_adaptiveTone.pending && m_adaptiveTone.capturePts == pts;
        if (!presenting && s.pending.size() < 5 &&
            ((p.wantsLut && it != b.frames.end() && !ready) || awaitingTone)) break;

        bool cut = !s.current || pts <= s.last || pts - s.last > UNITS / 4 ||
            !m_depth.SameColorScene(s.last, pts);
        // Play First may have sealed a neutral shot before either analyzer
        // started. Begin once on its first evidence, never rewrite queued frames.
        if (!cut && (s.current->sealed || pts - s.current->start > SceneAnalysisLimit)) {
            cut = (ready && !s.signatureReady) || (p.observation && !s.previousTone);
            if (!cut && !presenting && ready && !s.current->lut &&
                pts - s.current->start >= 2 * UNITS) {
                CRefTime clock;
                cut = SUCCEEDED(m_pFilter->StreamTime(clock)) &&
                    GetCompletedBufferTime(clock).ready >= UNITS;
            }
        }
        if (!cut && ready && s.signatureReady)
            cut = SceneBoundary(s.previous.data(), it->signature.data());
        if (!cut && p.observation && s.previousTone)
            cut = edition::adaptive_tone::Compare(*s.previousTone, *p.observation).cut;

        // Long takes: ignore a brief flash or movement, but reconsider a
        // sustained change of overall illumination or palette after 5 seconds.
        if (!cut && ready && s.signatureReady && pts - s.current->start >= 5 * UNITS) {
            std::array<float,3> delta{};
            for (size_t j=0; j<s.anchor.size(); ++j)
                delta[j%3] += (it->signature[j] - s.anchor[j]) / 64.f;
            const float change = (std::abs(delta[0])+std::abs(delta[1])+std::abs(delta[2])) / 3.f;
            if (change < .10f) s.changed = -1;
            else if (s.changed < 0) s.changed = pts;
            else if (pts - s.changed >= UNITS) cut = true;
        }
        if (cut) {
            if (s.current && !presenting) SealSceneGrade(*s.current);
            s.current = std::make_shared<SceneGrade>();
            s.current->start = s.current->nextSample = pts;
            s.changed = -1;
            s.signatureReady = false;
            s.previousTone.reset();
        }
        auto& grade = *s.current;
        p.frame->grade = s.current;
        // The paused observation has a guarded curve, not a ten-sample lock.
        const auto& initial = m_adaptiveTone.shot;
        if (cut && initial.locked < 0 && initial.activation == pts && initial.active) {
            grade.curve = initial.curve;
            grade.active = true;
        }
        if (ready) {
            if (!s.signatureReady) s.anchor = it->signature;
            s.previous = it->signature;
            s.signatureReady = true;
        }
        if (p.observation) {
            s.previousTone = *p.observation;
            if (!grade.sealed && grade.learner.locked < 0 && pts-grade.start <= SceneAnalysisLimit) {
                grade.learner.Observe(*p.observation, pts);
                if (grade.learner.locked >= 0) {
                    grade.curve = grade.learner.curve;
                    grade.active = grade.learner.active;
                }
            }
        }
        s.last = pts;
        s.pending.pop_front();
        if (presenting || grade.sealed || grade.samples.Locked()) continue;

        // A result may trail its signature by several frames. Take only
        // confirmed originals from this scene and in increasing PTS order.
        const SvdLutRawFrame* best = nullptr;
        for (const auto& f : b.frames) {
            if (f.fence || !f.b2SamplesReady || !f.parameters || !f.view ||
                f.pts < grade.nextSample || f.pts > pts || f.pts-grade.start > SceneAnalysisLimit)
                continue;
            if (!best || f.pts < best->pts) best = &f;
        }
        if (best && grade.samples.Add(best->parameters, best->b2Samples, best->colorFeatures)) {
            grade.nextSample = best->pts + SceneSampleSpacing;
            if (!grade.lut) {
                // Safe fallback for a presentation deadline before the fifth result.
                grade.lut = best->view.Get();
                grade.tone = svdlut::b2::luma::Analyze(best->b2Samples,
                    std::span<const float>(&best->parameters->lut[0][0],
                        svdlut::temporal::PackedValues)).tone.gains;
            }
        }
        if (grade.samples.Count() == edition::SceneLut::Capacity || pts-grade.start >= SceneAnalysisLimit)
            SealSceneGrade(grade);
    }
}

void CDX11VideoProcessor::StageSceneOriginal(const Tex2D_t& source, const CRect& visible,
    REFERENCE_TIME pts)
{
    auto& target = *m_completedTarget;
    if (target.sceneFrame && target.sceneFrame->pts == pts) return;
    auto& b = m_svdLutRawTest;
    auto& s = m_sceneAnalysis;
    if (!s.staging) {
        const auto first = s.waitOriginal;
        s = {};
        s.staging = true;
        // Feed the preroll original through the normal shot boundary checks.
        // Same-PTS replay already finds the exact capture below. Never carry
        // the grade across a seek, gap, or a detected change of scene.
        if (first >= 0 && first < pts && pts-first <= UNITS/4) {
            auto seed = std::make_shared<SceneFrame>();
            seed->pts = first;
            const bool rated = first == b.activationPts && m_pFilter->m_videoEnhancement.load() && !b.failed;
            s.pending.push_back({seed, {}, rated});
            const auto& shot = m_adaptiveTone.shot;
            if (shot.hasPrevious && shot.last == first) s.pending.back().observation = shot.previous;
            AdvanceSceneAnalysis();
            if (seed->grade && seed->grade->lut) vrstartup::Mark(vrstartup::WaitSceneSeed);
        }
    }
    auto frame = std::make_shared<SceneFrame>();
    frame->pts = pts;
    target.sceneFrame = frame;
    bool wantsLut = false;
    if (m_pFilter->m_videoEnhancement.load() && !b.failed &&
        (b.activationPts != INVALID_TIME || VideoEnhancementMayStart(false))) {
        if (!b.attempted) StartSvdLutRawTest();
        if (!b.failed && b.model.GetState() == svdlut::ModelWorker::State::Ready) {
            if (FAILED(PrepareSvdLutRawResources())) b.failed = true;
            else {
                BeginSvdLutAnalysis(source, visible, pts, 0, true);
                wantsLut = true;
            }
        }
    }
    if (m_adaptiveTone.allowDraw) ObserveAdaptiveTone(source, visible, pts, false);
    if (wantsLut) PollSvdLutTemporalQueue();
    s.pending.push_back({frame, {}, wantsLut});
    AdvanceSceneAnalysis();

    // Same bounded producer-side depth deadline as the original fused draw.
    // Nothing waits for depth on the presentation path.
    if (PerceptualEnabled() && (UsesDepthSr() || UsesDepthMfg()) &&
        visible == CRect(0,0,source.desc.Width,source.desc.Height)) {
        const auto ticket=m_pFilter->m_playbackCancel.Capture();
        m_depth.AwaitOriginal(pts,m_sampleDuration,ticket->Event());
        if (!ticket->Cancelled()) CaptureSceneDepth(*frame, source, visible, pts);
    }
}
