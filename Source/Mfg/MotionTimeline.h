// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CadencePreview.h"
#include "MotionOptimizer.h"

namespace mfg {
// Independent of RepeatFrameTiming: a selected phase never becomes a new
// media anchor. Recheck speculative spans against each committed interval.
class MotionTimeline {
    struct Pending {
        int64_t pts = -1, start = -1, end = -1;
        MotionPlan plan{};
    };
    Pending pending_[3]{};
    unsigned next_ = 0, count_ = 0, steps_ = 0;
    int64_t pts_ = -1, due_ = -1, epoch_ = -1;
    double hz_ = 0., delta_ = -1., fraction_ = 0., shift_ = 0.;
    bool flow_ = false;

    static MotionPlan Warp(double a, double b, unsigned slots, double x, double y, unsigned limit) {
        MotionPlan p;
        const double end = slots + b;
        if (end <= a) return {};
        unsigned k = 1;
        for (int j = a < 0 ? 0 : 1; j < end; ++j) {
            if (k >= limit || k >= 6) return {};
            const double alpha = std::round(256. * (j - a) / (end - a)) / 256.;
            if (!(alpha > 0. && alpha < 1.) || (p.count && alpha <= p.alpha[p.count-1]) ||
                std::abs(x + (y-x)*alpha - j) > 1.000001) return {};
            p.phase[p.count] = k++;
            p.alpha[p.count] = float(alpha);
            p.due[p.count++] = j;
        }
        if (!b) {
            p.alpha[p.count] = 1.f;
            p.due[p.count++] = slots;
        }
        p.multiplier = k;
        return p;
    }
public:
    void Reset() { *this = {}; }
    MotionPlan Select(const CadencePreview& preview, const PreviewTiming::Forecast& prediction,
                      const PresentationTiming& grid, int64_t previous, int64_t current,
                      int64_t epoch, double hz, unsigned limit, bool flow) {
        if (previous != pts_ || grid.previous != due_ || hz != hz_ || flow != flow_ || epoch != epoch_)
            Reset();
        if (!grid.slots || grid.slots > limit || !(hz >= 24 && hz <= 1000) ||
            grid.previous < epoch || epoch < 0 || current <= previous || grid.current <= grid.previous) {
            Reset();
            return {};
        }
        const double tick = 1e7 / hz;
        const auto start = std::llround((grid.previous - epoch) / tick);
        auto at = [&](int64_t slot) { return epoch + std::llround((start + slot) * tick); };
        if (at(0) != grid.previous || at(grid.slots) != grid.current) {
            Reset();
            return {};
        }
        const auto& samples = preview.Samples();
        double delta = -1.;
        for (const auto& s : samples) if (s.pts == current) delta = s.delta;
        MotionWindow w;
        w.limit = limit;
        w.previousFraction = fraction_;
        w.delta[0] = delta_;
        w.steps[0] = steps_;
        w.pts[0] = (previous - epoch) / tick - start;
        w.pts[1] = (current - epoch) / tick - start;
        const bool full = prediction.steps[2] && prediction.steps[0] == grid.slots &&
                          prediction.samples[0] < prediction.samples[1] &&
                          prediction.samples[1] < prediction.samples[2] &&
                          prediction.samples[2] < samples.size() &&
                          samples[prediction.samples[0]].pts == current;
        if (full) {
            for (unsigned j = 0; j < 3; ++j) {
                const auto& s = samples[prediction.samples[j]];
                w.pts[j+1] = (s.pts - epoch) / tick - start;
                w.steps[j+1] = prediction.steps[j];
                w.delta[j+1] = s.delta;
                std::copy(s.cells.begin(), s.cells.end(), w.cells[j+1]);
            }
        }
        MotionPlan result;
        if (flow) {
            double b = full ? FlowShift(w) : 0.;
            if (b || shift_) {
                result = Warp(shift_, b, grid.slots, w.pts[0], w.pts[1], limit);
                if (!result.count) {
                    b = 0.;
                    if (shift_) result = Warp(shift_, 0., grid.slots, w.pts[0], w.pts[1], limit);
                }
                for (unsigned j = 0; j < result.count; ++j) result.due[j] = at(result.due[j]);
            }
            shift_ = b;
        } else {
            if (next_ == count_ && full) {
                MotionPlan plans[3]{};
                next_ = 0;
                count_ = OptimizeMotion(w, plans);
                unsigned offset = 0;
                for (unsigned j = 0; j < count_; ++j) {
                    auto& p = plans[j];
                    for (unsigned f = 0; f < p.count; ++f) p.due[f] = at(p.due[f]);
                    pending_[j] = {samples[prediction.samples[j]].pts, at(offset),
                                   at(offset + w.steps[j+1]), p};
                    offset += w.steps[j+1];
                }
            }
            if (next_ < count_) {
                const auto& pending = pending_[next_++];
                if (pending.pts == current && pending.start == grid.previous && pending.end == grid.current &&
                    pending.plan.multiplier <= limit && delta >= .20 && delta <= 24.)
                    result = pending.plan;
                else next_ = count_ = 0;
            }
        }
        flow_ = flow;
        epoch_ = epoch;
        hz_ = hz;
        pts_ = current;
        due_ = grid.current;
        steps_ = grid.slots;
        delta_ = delta;
        fraction_ = result.count ? result.alpha[result.count-1] -
            (result.count > 1 ? result.alpha[result.count-2] : 0.) : 1. / grid.slots;
        return result;
    }
};
}
