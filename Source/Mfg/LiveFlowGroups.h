// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Playback-native frame-group scheduler for the DLSSG path. Unlike a flat
// picture queue, a completed NGX evaluation is one coherent time interval:
// its interpolated phases followed by its OWN source frame. Keep this sequence
// intact whenever the display can still accept it. Source replacement is
// permitted only by the selected protection mode at submit time.
//
// This is an original MPC-VR implementation guided by the observed Live Flow
// system-level behavior; it does not contain Manager's copyrighted code.
#include "FrameQueue.h"
#include "LiveFlowMediaClock.h"
#include "AdaptiveSourceCadence.h"
#include "BufferedPhasePlan.h"
#include "MotionPlan.h"
#include "RepeatFrameTiming.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <vector>

namespace mfg {

class LiveFlowGroups {
    struct Group {
        uint64_t serial = 0;
        std::vector<QueuedFrame> pictures; // phases in PTS order, original last
        size_t next = 0;
        int64_t phaseTicks = 0;             // QPC ticks per interpolated phase
    };
    std::deque<Group> groups_;
    unsigned generatedPending_ = 0;
    uint64_t groupsCompleted_ = 0;
    uint64_t phasesMissed_ = 0;
    double typicalSpan_ = 0.0; // DirectShow 100-ns units; detect cuts/stalls
    LiveFlowMediaClock clock_;
    AdaptiveSourceCadence dynamicCadence_;

    // Validate the entire selection before claiming any bank views. Motion
    // plans use one-based G indices and an optional terminal zero for B.
    static bool SelectMotionPhases(const MotionPlan& plan, const Batch& batch, int64_t span,
                                   BufferedPhasePlan<MaxMultiplier>& selected) {
        if (!plan.count || plan.count > MaxMultiplier || batch.generated > MaxGenerated ||
            plan.multiplier != batch.generated + 1 || plan.count > plan.multiplier) return false;
        auto lastPts = batch.previous;
        for (unsigned i = 0; i < plan.count; ++i) {
            const auto phase = plan.phase[i];
            if (i && plan.due[i] <= plan.due[i - 1]) return false;
            if (!phase) {
                if (i + 1 != plan.count) return false;
                selected.frames[i] = {MaxGenerated, batch.current, plan.due[i]};
            } else {
                const auto alpha = plan.alpha[i];
                if (phase > batch.generated || (i && phase <= plan.phase[i - 1]) ||
                    span <= 0 || span > 2'500'000 || !(alpha > 0 && alpha < 1)) return false;
                const auto stamp = batch.previous + std::llround(double(span) * alpha);
                if (stamp <= lastPts || stamp >= batch.current) return false;
                selected.frames[i] = {phase - 1, stamp, plan.due[i]};
                lastPts = stamp;
            }
        }
        selected.count = plan.count;
        return true;
    }

    void RemoveEmptyFront() {
        while (!groups_.empty() && groups_.front().next >= groups_.front().pictures.size()) {
            ++groupsCompleted_;
            groups_.pop_front();
        }
    }
    void DropPhase(Group& group, QueueDrops& drops) {
        auto& picture = group.pictures[group.next++];
        // Original frames are the last picture of every group and cannot be
        // removed here, including when deadlines have passed.
        if (picture.index == MaxGenerated) { --group.next; return; }
        drops.Count(picture.index);
        ++phasesMissed_;
        if (generatedPending_ > 0) --generatedPending_;
    }
public:
    enum class DeadlineMode { Qpc, StreamTime };

    void Clear() {
        groups_.clear();
        generatedPending_ = 0;
        typicalSpan_ = 0.0;
        dynamicCadence_.Reset();
        clock_.Reset();
    }
    unsigned RetireLegacyRoute() {
        QueueDrops drops;
        for (auto& group : groups_) {
            while (group.next < group.pictures.size() &&
                   group.pictures[group.next].index != MaxGenerated) DropPhase(group, drops);
            if (group.next < group.pictures.size()) group.pictures.back().legacyRoute.retired = true;
        }
        RemoveEmptyFront();
        typicalSpan_ = 0.0;
        dynamicCadence_.Reset();
        // Retained original deadlines still belong to this QPC clock.
        return drops.generated;
    }
    unsigned PendingOriginals() const {
        unsigned total = 0;
        for (const auto& g : groups_)
            if (g.next < g.pictures.size()) ++total; // original is always last
        return total;
    }
    // Every unfinished group owns exactly one source snapshot at its end.
    // Never carry generated-bank views across a processing-order transition.
    std::vector<QueuedFrame> PendingOriginalFrames() const {
        std::vector<QueuedFrame> originals;
        for (const auto& group : groups_) {
            if (group.next < group.pictures.size()) {
                const auto& source = group.pictures.back();
                if (source.index == MaxGenerated) originals.push_back(source);
            }
        }
        return originals;
    }
    unsigned PendingGenerated() const { return generatedPending_; }
    size_t PendingGroups() const { return groups_.size(); }
    uint64_t CompletedGroups() const { return groupsCompleted_; }
    uint64_t MissedPhases() const { return phasesMissed_; }

    QueueDrops Add(const Batch& batch, int64_t qpc, int64_t stream,
                   double frequency, int64_t videoDelay, double refreshHz,
                   bool nativeInput, unsigned bankCount, bool autoCadence = false,
                   bool adaptiveSourceTiming = false, bool repeatBridge = false,
                   const PresentationTiming& timing = {}, DeadlineMode deadlineMode = DeadlineMode::Qpc,
                   LegacyPictureRoute route = {}, const MotionPlan* plan = nullptr) {
        QueueDrops drops;
        if (!batch.serial || !batch.original) return drops;
        bankCount = std::clamp(bankCount, 2u, 4u);
        const bool usesQpc = deadlineMode == DeadlineMode::Qpc;
        if (usesQpc) clock_.Observe(qpc, stream, frequency);
        // An NGX output bank is recyclable, not a persistent frame store.
        // Recycle only synthetic phases. Originals hold independent snapshots.
        for (auto& g : groups_) {
            if (batch.serial <= g.serial || batch.serial - g.serial < bankCount) continue;
            while (g.next < g.pictures.size() &&
                   g.pictures[g.next].index != MaxGenerated) DropPhase(g, drops);
        }
        RemoveEmptyFront();

        Group group;
        group.serial = batch.serial;
        const int64_t span = batch.previous >= 0 && batch.current > batch.previous
                           ? batch.current - batch.previous : 0;
        bool unusual = span <= 0 || span > 2'500'000;
        if (!unusual && !repeatBridge && typicalSpan_ > 0.0)
            unusual = double(span) > std::max(2.5 * typicalSpan_, typicalSpan_ + 250'000.0);
        if (!repeatBridge && span > 0 && span <= 2'500'000)
            typicalSpan_ = typicalSpan_ > 0.0
                ? typicalSpan_ + (unusual ? .04 : .12) * (double(span) - typicalSpan_)
                : double(span);
        // Stage 3.2 is strictly opt-in; the CFR Golden branch above remains
        // unchanged. Only the admission of *generated* phases is affected.
        // The repeat timing path can supply separate presentation deadlines.
        if (adaptiveSourceTiming && !repeatBridge) {
            const auto cadence = dynamicCadence_.Observe(span);
            unusual = cadence == AdaptiveSourceCadence::Kind::Invalid ||
                      cadence == AdaptiveSourceCadence::Kind::IsolatedLongGap;
        }

        const unsigned totalPhases = std::min(batch.generated, MaxGenerated);
        unsigned phases = unusual ? 0u : totalPhases;
        // The original owns the last slot. Select only as many phases as
        // the interval can present before assigning them to distinct slots.
        if (!usesQpc && timing.slots) phases = std::min(phases, timing.slots - 1);
        // When the display cannot use every phase, select evenly distributed
        // NGX indices, preserving the source PTS and the model's phase order.
        if (phases && !autoCadence && std::isfinite(refreshHz) && refreshHz > 0.0) {
            const auto slots = unsigned(std::max(0.0, std::floor(refreshHz * double(span) / 1e7 + .05)));
            phases = std::min(phases, slots > 0 ? slots - 1u : 0u);
        }
        auto append = [&](int64_t stamp, int64_t presentAt, unsigned index) {
            // Buffered groups are taken in stream order and checked against
            // presentationTime by the completed-frame presenter.
            int64_t deadline = 0;
            if (usesQpc) {
                bool valid = false;
                deadline = clock_.Deadline(presentAt, videoDelay, qpc, frequency, valid);
                if (!valid && index != MaxGenerated) { drops.Count(index); return; }
            }
            if (index != MaxGenerated && generatedPending_ >= MaxMultiplier * bankCount) {
                drops.Count(index); return;
            }
            group.pictures.push_back({deadline, stamp, batch.serial, index, nativeInput,
                                      index == MaxGenerated ? batch.original : nullptr,
                                      index == MaxGenerated ? -1 : batch.previous, presentAt + videoDelay, route});
            if (index != MaxGenerated) ++generatedPending_;
        };
        if (!usesQpc && plan && (!unusual || !batch.generated)) {
            BufferedPhasePlan<MaxMultiplier> selected;
            if (SelectMotionPhases(*plan, batch, span, selected)) {
                for (unsigned i = 0; i < selected.count; ++i) {
                    const auto& frame = selected.frames[i];
                    append(frame.mediaPts, frame.presentationTime, frame.index);
                    if (!i && frame.index != MaxGenerated && frame.presentationTime == timing.previous &&
                        !group.pictures.empty()) group.pictures.front().replacesPrevious = true;
                }
                if (selected.frames[selected.count - 1].index != MaxGenerated) {
                    // Keep B as the bank endpoint and fallback even when the
                    // last visible slot belongs to G at the same deadline.
                    append(batch.current, timing.End(batch.current), MaxGenerated);
                    group.pictures.back().hiddenOriginal = group.pictures.size() > 1;
                }
                groups_.push_back(std::move(group));
                return drops;
            }
        }
        // Pick a better NGX phase when the display slots are full. A missing
        // phase must keep its existing slot so it does not shift the cadence.
        const bool planInDisplaySlots = !usesQpc && timing.slots > 1 &&
            totalPhases > timing.slots - 1 && phases == timing.slots - 1;
        if (phases && span > 0 && planInDisplaySlots) {
            const auto buffered = PlanBufferedPhases<MaxGenerated>(batch.previous, batch.current,
                timing.Start(batch.previous), timing.End(batch.current), totalPhases, timing.slots);
            for (unsigned i = 0; i < buffered.count; ++i) {
                const auto& phase = buffered.frames[i];
                append(phase.mediaPts, phase.presentationTime, phase.index);
            }
        } else if (phases && span > 0) {
            const unsigned whole = totalPhases + 1u;
            const auto originalDue = timing.End(batch.current);
            auto previousDue = timing.Start(batch.previous);
            for (unsigned i = 1; i <= phases; ++i) {
                const unsigned phase = std::clamp((i * whole + (phases + 1u) / 2u) / (phases + 1u), 1u, whole - 1u);
                const auto due = timing.Phase(batch.previous, batch.current, phase, whole);
                if (!usesQpc && (due <= previousDue || due >= originalDue)) continue;
                const auto stamp = batch.previous + span * phase / whole;
                append(stamp, due, phase - 1u);
                previousDue = due;
            }
            if (usesQpc) {
                const auto spanQpc = double(timing.End(batch.current) - timing.Start(batch.previous)) * frequency / 1e7;
                if (std::isfinite(spanQpc) && spanQpc > 0.0)
                    group.phaseTicks = int64_t(spanQpc / double(phases + 1u));
            }
        }
        // The source picture is appended even if the clock mapping, refresh
        // estimate, or entire NGX generation failed; never drop it here.
        append(batch.current, timing.End(batch.current), MaxGenerated);
        groups_.push_back(std::move(group));
        return drops;
    }

    std::vector<QueuedFrame> TakeBufferedGroup() {
        if (groups_.empty()) return {};
        auto pictures = std::move(groups_.front().pictures);
        groups_.pop_front();
        generatedPending_ = 0;
        return pictures;
    }

    bool Next(int64_t& deadline, int64_t submitLeadTicks = 0, int64_t originalLeadTicks = -1) const {
        for (const auto& group : groups_) {
            if (group.next >= group.pictures.size()) continue;
            const auto& picture = group.pictures[group.next];
            const auto lead = picture.index == MaxGenerated && originalLeadTicks >= 0
                ? originalLeadTicks : submitLeadTicks;
            deadline = picture.deadline - std::max<int64_t>(0, lead);
            return true;
        }
        return false;
    }

    std::optional<QueuedFrame> TakeReplacement(int64_t now, int64_t leadTicks, int64_t refreshTicks,
        OriginalFrameProtection mode, QueueDrops& drops, const GeneratedReady& ready) {
        if (mode == OriginalFrameProtection::Force || groups_.size() < 2) return std::nullopt;
        const auto& source = groups_.front().pictures.back();
        if (source.deadline > now || source.legacyRoute.retired) return std::nullopt;
        const int64_t eligible = now + leadTicks;
        const bool prefer = mode == OriginalFrameProtection::Prefer;
        size_t bestGroup = 0, bestPicture = 0;
        const size_t end = prefer ? 2 : groups_.size();
        for (size_t g = 1; g < end; ++g) {
            const auto& group = groups_[g];
            if (group.pictures.back().legacyRoute.retired || group.pictures[group.next].deadline > eligible) break;
            const bool endpointDue = group.pictures.back().deadline <= eligible;
            const int64_t maxLate = group.phaseTicks * 3 / 4;
            for (size_t i = group.next; i < group.pictures.size(); ++i) {
                const auto& frame = group.pictures[i];
                if (frame.deadline > eligible) break;
                if (!CanReplaceOriginal(mode, source.deadline, source.timestamp,
                        frame.deadline, frame.timestamp, frame.interpolationStart, refreshTicks)) continue;
                if (frame.index != MaxGenerated &&
                    (endpointDue || (maxLate > 0 && now > frame.deadline + maxLate) ||
                     !ready(frame.serial, frame.index))) continue;
                bestGroup = g;
                bestPicture = i;
            }
        }
        if (!bestGroup) return std::nullopt;
        for (size_t g = 0; g < bestGroup; ++g) {
            auto& group = groups_[g];
            while (group.next + 1 < group.pictures.size()) DropPhase(group, drops);
            drops.Count(MaxGenerated);
            ++group.next;
        }
        auto& group = groups_[bestGroup];
        while (group.next < bestPicture) DropPhase(group, drops);
        const auto selected = group.pictures[group.next++];
        if (selected.index != MaxGenerated) --generatedPending_;
        RemoveEmptyFront();
        return selected;
    }
    // Non-consuming view for the precomposition pass. A frame is not removed
    // from the group until its D3D11 draw is successfully enqueued. This is
    // essential for source-frame integrity on an allocation/device failure.
    // Preparation can begin a whole refresh before presentation. That early
    // eligibility window must NOT be used to decide that the following real
    // picture is already due: doing so silently removes NGX phases when the
    // generation step is close to one display refresh (e.g. 29.97 x2 / 60 Hz).
    // A negative guard preserves the Stage 1/default scheduling semantics.
    std::optional<QueuedFrame> PeekReady(int64_t now, int64_t leadTicks,
                                        const GeneratedReady& ready = {},
                                        int64_t sourceGuardLeadTicks = -1) const {
        if (groups_.empty()) return std::nullopt;
        const auto& group = groups_.front();
        if (group.next >= group.pictures.size()) return std::nullopt;
        const auto& picture = group.pictures[group.next];
        const int64_t eligible = now + std::max<int64_t>(0, leadTicks);
        if (picture.deadline > eligible) return std::nullopt;
        if (picture.index != MaxGenerated) {
            const auto& original = group.pictures.back();
            const int64_t maxLate = group.phaseTicks > 0 ? group.phaseTicks * 3 / 4 : 0;
            const int64_t sourceEligible = now + (sourceGuardLeadTicks < 0
                ? std::max<int64_t>(0, leadTicks) : sourceGuardLeadTicks);
            if (original.deadline <= sourceEligible ||
                (maxLate > 0 && now > picture.deadline + maxLate) ||
                (ready && !ready(picture.serial, picture.index))) return std::nullopt;
        }
        return picture;
    }
    std::optional<QueuedFrame> TakeDue(int64_t qpc, QueueDrops& drops,
                                       int64_t submitLeadTicks = 0,
                                       const GeneratedReady& ready = {},
                                       int64_t sourceGuardLeadTicks = -1) {
        const int64_t now = qpc;
        const int64_t eligible = now + std::max<int64_t>(0, submitLeadTicks);
        for (;;) {
            RemoveEmptyFront();
            if (groups_.empty()) return std::nullopt;
            auto& group = groups_.front();
            auto& first = group.pictures[group.next];
            if (first.deadline > eligible) return std::nullopt;
            if (first.index != MaxGenerated) {
                const auto& original = group.pictures.back();
                // Late phases must never be squeezed immediately in front of
                // a due source picture, producing a rapid two-picture burst.
                const int64_t sourceEligible = now + (sourceGuardLeadTicks < 0
                    ? std::max<int64_t>(0, submitLeadTicks) : sourceGuardLeadTicks);
                const bool sourceDue = original.deadline <= sourceEligible;
                const int64_t maxLate = group.phaseTicks > 0 ? group.phaseTicks * 3 / 4 : 0;
                const bool phaseTooLate = maxLate > 0 && now > first.deadline + maxLate;
                if (sourceDue || phaseTooLate) {
                    DropPhase(group, drops);
                    continue;
                }
                // When submitting a few milliseconds ahead of its PTS, an
                // asynchronous NGX output may still be in flight. Wait until
                // the scheduled time rather than removing it prematurely.
                // Once late, omit ONLY the synthetic phase: the original
                // remains queued in the same group and is never blocked.
                if (ready && !ready(first.serial, first.index)) {
                    if (now < first.deadline) return std::nullopt;
                    DropPhase(group, drops);
                    continue;
                }
            }
            QueuedFrame selected = first;
            ++group.next;
            if (selected.index != MaxGenerated && generatedPending_ > 0) --generatedPending_;
            RemoveEmptyFront();
            return selected;
        }
    }
};
} // namespace mfg
