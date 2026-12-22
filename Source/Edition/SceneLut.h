// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../DLSS/SvdLutModel.h"
#include "SvdLutB2AdaptiveLuma.h"
#include "SvdLutTemporalStatistics.h"

namespace edition {

// The owner admits unique original PTS from a single scene, in time order.
// Keep inference results immutable, independent of the temporal cache slots.
class SceneLut {
public:
    static constexpr size_t Capacity = 5;
    std::shared_ptr<const svdlut::Parameters> selected;
    std::array<float, 3> tone = svdlut::b2::luma::NoLuma;

    size_t Count() const noexcept { return count; }
    bool Locked() const noexcept { return locked; }

    bool Add(const std::shared_ptr<const svdlut::Parameters>& lut,
             const svdlut::b2::refined::SourceSamples& samples,
             const svdlut::temporal::Features& features)
    {
        if (locked || count == Capacity || !lut) return false;
        auto& candidate = candidates[count];
        // The worker result and its features were published together by PollSvdLutTemporalQueue.
        candidate.features = features;
        candidate.samples = samples;
        candidate.lut = lut;
        ++count;
        return true;
    }

    // Seal even an empty set at the presentation deadline. A late model
    // result must not switch the grade halfway through this scene.
    void Lock()
    {
        if (locked) return;
        locked = true;
        if (!count) return;

        // L1 medoid in shader-probe space. Use all four edge variants
        // equally, retaining the earliest sample on ties.
        std::array<double, Capacity> cost{};
        for (size_t i = 0; i < count; ++i) {
            for (size_t j = 0; j < count; ++j) {
                const auto& a = candidates[i].features;
                const auto& b = candidates[j].features;
                for (size_t k = 0; k < a.size(); ++k) cost[i] += std::abs(a[k] - b[k]);
            }
        }
        const size_t best = size_t(std::min_element(cost.begin(), cost.begin() + count) - cost.begin());
        selected = candidates[best].lut;

        // All source observations must be safe under the SAME chosen LUT.
        float cap = svdlut::b2::luma::MaximumParticipation;
        for (size_t i = 0; i < count; ++i) {
            const auto result = svdlut::b2::luma::Analyze(candidates[i].samples, Packed(*selected));
            cap = (std::min)(cap, result.tone.gains[0]);
            candidates[i].lut.reset();
        }
        tone.fill(cap);
    }

private:
    static std::span<const float> Packed(const svdlut::Parameters& lut)
    {
        static_assert(sizeof(lut.lut) == svdlut::temporal::PackedValues * sizeof(float));
        return {&lut.lut[0][0], svdlut::temporal::PackedValues};
    }

    struct Candidate {
        std::shared_ptr<const svdlut::Parameters> lut;
        svdlut::temporal::Features features;
        svdlut::b2::refined::SourceSamples samples;
    };
    std::array<Candidate, Capacity> candidates{};
    size_t count = 0;
    bool locked = false;
};

} // namespace edition
