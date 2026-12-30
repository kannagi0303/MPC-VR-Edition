// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "AutoCadence.h"
#include "CadencePreview.h"
#include "DecodedFrameDifference.h"

namespace mfg {
// A B C D E F. Only B may be replaced. Keep the original repeat classifier
// independent: a tiny A->B change needs both a full decoded comparison and
// positive evidence that movement resumes beyond B.
inline bool CanReconstruct(const CadencePreview& preview, const DifferenceSummary& summary,
    int64_t previous, int64_t current, int64_t period, int64_t epoch, double hz,
    unsigned limit, FrameDifference difference)
{
    if ((difference != FrameDifference::Different && difference != FrameDifference::LowMotion) ||
        !summary.WithinReconstructionBounds() || period < 80'000 || period > 800'000 ||
        previous < 0 || previous < epoch || epoch < 0 || limit < 2) return false;

    const auto& p = preview.Samples();
    if (p[0].pts != previous || p[1].pts != current || !CadencePreview::TinyChange(p[1])) return false;
    for (size_t i = 1; i < p.size(); ++i) {
        if (std::abs(p[i].pts - p[i-1].pts - period) > period/12 ||
            p[i].delta < 0 || p[i].delta > 24) return false;
    }
    // Avoid holds, isolated flashes and abrupt motion changes. Do not
    // require a periodic duplicate pattern. C must fit the display budget.
    const bool continuous = CadencePreview::ResumedMotion(p[2], p[3]) &&
        (p[4].delta >= CadencePreview::Weak || p[5].delta >= CadencePreview::Weak);
    // For a second weak interval C->D, require another sustained step
    // after E. This never changes the decoded duplicate classification.
    const bool interrupted = !continuous && CadencePreview::InterruptedMotion(p[1], p[2], p[3], p[4]) &&
        CadencePreview::ResumedMotion(p[4], p[5]);
    return (continuous || interrupted) &&
        RepeatFitsDisplayBudget(previous, current, p[2].pts-current, epoch, hz, limit);
}
} // namespace mfg
