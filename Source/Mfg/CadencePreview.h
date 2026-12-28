// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "RepeatFrameTiming.h"
#include <cstddef>
#include <span>

namespace mfg {
// Sparse luma evidence alone must never discard an original.
struct LumaSketch {
    static constexpr unsigned Rows = 32, Columns = 128;
    std::array<uint8_t, Rows * Columns> values{};
    static unsigned Row(unsigned y, unsigned height) {
        return ((2 * y + 1) * (height / 2) / (2 * Rows)) * 2;
    }
    static LumaSketch Read(const uint8_t* data, size_t pitch, unsigned width, unsigned height) {
        LumaSketch result;
        if (!data || width < 8 || height < 2 || pitch < width) return result;
        for (unsigned y = 0; y < Rows; ++y) {
            const auto* line = data + Row(y, height) * pitch;
            for (unsigned x = 0; x < Columns; ++x) {
                const auto* p = line + (2*x + 1) * (width - 8) / (2*Columns);
                unsigned sum = 0;
                for (unsigned k = 0; k < 8; ++k) sum += p[k] + p[pitch + k];
                result.values[y*Columns + x] = uint8_t((sum + 8) / 16);
            }
        }
        return result;
    }
    double Difference(const LumaSketch& other) const {
        unsigned sum = 0;
        for (size_t i = 0; i < values.size(); ++i)
            sum += std::abs(int(values[i]) - int(other.values[i]));
        return double(sum) / values.size();
    }
};

class CadencePreview {
    friend class PreviewTiming;
    struct Sample { int64_t pts = -1; double delta = -1; unsigned peak = 0; std::array<double,32> cells{}; };
    std::array<Sample, 6> samples_{};
    static Sample Compare(int64_t pts, const LumaSketch& previous, const LumaSketch& sketch) {
        unsigned sum = 0, peak = 0;
        std::array<unsigned,32> sums{};
        for (size_t i = 0; i < sketch.values.size(); ++i) {
            const auto d = unsigned(std::abs(int(sketch.values[i]) - int(previous.values[i])));
            sum += d;
            sums[(i / (8 * LumaSketch::Columns)) * 8 + (i % LumaSketch::Columns) / 16] += d;
            peak = (std::max)(peak, d);
        }
        Sample result{pts, double(sum) / sketch.values.size(), peak};
        for (size_t k = 0; k < sums.size(); ++k) result.cells[k] = sums[k] / 128.;
        return result;
    }
public:
    // Owned by the newer original. Stage IDs also cover CPU inputs, where
    // there is no GPU comparison ticket. Never key a pair on PTS alone.
    struct Original {
        LumaSketch luma;
        uint64_t id = 0, from = 0;
        Sample pair;
        void Begin(uint64_t serial) { id = serial; from = 0; }
    };
    static constexpr double Weak = .20;
    static bool TinyChange(const Sample& b) {
        return b.delta >= 0 && b.delta < .12 && b.peak <= 12;
    }
    static bool ResumedMotion(const Sample& c, const Sample& d) {
        const double low = (std::min)(c.delta, d.delta);
        return low >= Weak && (std::max)(c.delta, d.delta) <= 2 * low;
    }
    // B and D barely change. Require both intervening steps to move
    // comparable parts of the image, not just have similar global means.
    static bool InterruptedMotion(const Sample& b, const Sample& c, const Sample& d, const Sample& e) {
        if (!TinyChange(b) || !TinyChange(d) || b.delta > .05 || b.peak > 4 ||
            c.delta < 1. || e.delta < 1. || !ResumedMotion(c, e)) return false;
        const double low = (std::min)(c.delta, e.delta);
        if ((std::max)(c.delta, e.delta) > 1.5 * low) return false;
        double shared = 0.;
        for (size_t i = 0; i < b.cells.size(); ++i) {
            if (b.cells[i] > .25) return false;
            shared += (std::min)(c.cells[i], e.cells[i]);
        }
        return shared >= .5 * low * c.cells.size();
    }
    // Right aligned A B C D E. F is optional, but never waive the full
    // A..F guard for a potential replacement of B.
    bool NeedsFourth() const {
        if (samples_[1].pts < 0 || samples_[0].pts >= 0) return false;
        const auto& a = samples_;
        if (TinyChange(a[2]) && ResumedMotion(a[3], a[4])) return true;
        if (InterruptedMotion(a[2], a[3], a[4], a[5])) return true;
        // A three-span forecast needs two future motion samples. Consecutive
        // weak changes already veto planning regardless of F.
        return a[2].delta >= Weak && a[3].delta < Weak &&
               a[4].delta >= Weak && a[5].delta < Weak;
    }
    const auto& Samples() const { return samples_; }
    // F is extra evidence for reconstruction only. If B is retained,
    // forecast over the same A..E as before, with indices into Samples().
    std::span<const Sample> PlanningSamples() const {
        const bool confirmation = samples_[0].pts >= 0 && TinyChange(samples_[1]) && TinyChange(samples_[3]);
        return {samples_.data(), samples_.size() - size_t(confirmation)};
    }
    void Clear() { samples_.fill(Sample{}); }
    void Append(int64_t pts, Original& current, const Original* previous) {
        if (!previous || pts <= samples_.back().pts) {
            if (samples_.back().pts >= 0) Clear();
            samples_.back().pts = pts;
            return;
        }
        if (!current.from || current.from != previous->id || current.pair.pts != pts) {
            current.pair = Compare(pts, previous->luma, current.luma);
            current.from = previous->id;
        }
        for (size_t i = 1; i < samples_.size(); ++i) samples_[i-1] = samples_[i];
        samples_.back() = current.pair;
    }
};

class PreviewTiming : public RepeatFrameTiming {
    // Approximate the displacement cost of moving a retained picture by
    // one refresh. Both planners use the same 8-bit luma sketch scale.
    static double ShiftPenalty(double incoming, double outgoing, int64_t shorterSpan) {
        return .20 * (std::max)(incoming, outgoing) / (std::max)(int64_t{1}, shorterSpan);
    }
    // Compare two adjoining spans with the end pinned to its media grid.
    // A delayed middle anchor is paid back at the next retained picture.
    // The decoded reduction includes chroma; use it to veto weak evidence,
    // never as a direct substitute for the sparse luma measurement.
    static int64_t MotionSlot(const CadencePreview& preview, size_t i, int64_t current, int64_t anchor,
        int64_t epoch, double refresh, int64_t period, unsigned repeats, unsigned limit,
        double decodedMean) {
        const auto a = preview.PlanningSamples();
        const auto slot = [&](size_t j) { return std::llround(double(a[j].pts - epoch) / refresh); };
        const auto raw = std::llround(double(current - epoch) / refresh);
        const auto first = raw - anchor;
        if (repeats && first == limit + 1 && std::abs(double(raw - 1) - double(current - epoch) / refresh) <= 1.0000001)
            return raw - 1;
        if (first < 2 || first > limit) return -1;
        // End of a confirmed bridge, including a short preview at EOF.
        if (repeats) return raw;
        if (i + 2 >= a.size() || a[i+1].delta < 0 || a[i+1].delta >= CadencePreview::Weak) return -1;
        size_t j = i + 1;
        for (; j < a.size(); ++j) {
            if (std::abs(a[j].pts - a[j-1].pts - period) > period/12 ||
                a[j].delta < 0 || a[j].delta > 40) return -1;
            if (a[j].delta >= CadencePreview::Weak) break;
        }
        // Multiple weak pictures may be a hold. Do not advance its start,
        // which could leave more slots than the generator can cover.
        if (j != i + 2 || j == a.size()) return raw;
        const auto second = slot(j) - raw;
        if (second <= first || second > limit || a[i].delta < CadencePreview::Weak || a[i].delta > 40 ||
            (decodedMean >= 0 && (decodedMean < .20 || decodedMean > 40))) return raw;
        // Compare change per display step. Allow for sublinear growth of
        // absolute pixel differences with displacement (texture saturation).
        const double ratio = a[j].delta / a[i].delta;
        const double durationRatio = double(second) / first;
        // Moving the middle picture by a refresh can visibly displace a
        // fast subject even when both spans have similar total change.
        // Estimate that exposure using the larger luma change over the
        // shorter span. Require a stronger case for retiming as it grows.
        if (ratio + ShiftPenalty(a[i].delta, a[j].delta, first) >= 1. + .20 * (durationRatio - 1.)) return raw;
        const auto balanced = (first + second) / 2;
        // Integer-ms PTS (e.g. 33 instead of 33.333) can straddle a
        // refresh boundary. Allow half a timestamp tick on that grid.
        const double rounding = current % 10000 == 0 && epoch % 10000 == 0 ? 5000. : 0.;
        return balanced > first && double(raw + 1) * refresh - double(current - epoch) <= refresh + rounding + .5
            ? raw + 1 : raw;
    }
public:
    using RepeatFrameTiming::Observe;
    // Forecast only. Never commit future decisions to the media clock.
    struct Forecast {
        unsigned steps[3]{};
        size_t samples[3]{};
    };
    // A may already have moved by one refresh. Require room for G from
    // the committed slot, even if C falls back to its nearest raw slot.
    bool HasReconstructionRoom(int64_t previous, int64_t end, int64_t epoch, double hz, unsigned limit) const {
        if (lastSlot_ < 0 || previous != lastMediaPts_ || epoch != lastEpoch_ ||
            hz != lastRefreshHz_ || !(hz >= 24 && hz <= 1000) || end <= previous) return false;
        const auto span = std::llround(double(end - epoch) / (1e7 / hz)) - lastSlot_;
        return span >= 2 && span <= limit;
    }

    PresentationTiming Observe(int64_t previous, int64_t current, int64_t inputPeriod,
        unsigned repeats, bool eligible, int64_t epoch, double hz, unsigned limit,
        const CadencePreview& preview, unsigned* plannedAhead = nullptr, bool reconstructing = false,
        double decodedMean = -1., Forecast* forecast = nullptr) {
        if (forecast) *forecast = {};
        if (plannedAhead) *plannedAhead = 0;
        const auto anchor = lastSlot_;
        const unsigned prior = slots_;
        const bool same = previous == lastMediaPts_ && epoch == lastEpoch_ && hz == lastRefreshHz_;
        auto timing = RepeatFrameTiming::Observe(previous,current,inputPeriod,repeats,eligible,epoch,hz,limit);
        if (reconstructing && same && anchor >= 0 && timing.slots < 2 && hz >= 24 && hz <= 1000) {
            const double refresh = 1e7 / hz;
            const auto raw = std::llround(double(current - epoch) / refresh);
            if (raw - anchor >= 2 && raw - anchor <= limit) {
                lastSlot_ = raw;
                slots_ = unsigned(raw - anchor);
                lastPresentationPts_ = epoch + std::llround(raw * refresh);
                timing = {timing.previous, lastPresentationPts_, slots_};
            }
        }
        if (!eligible || !same || anchor < 0 || epoch < 0 || limit < 2 ||
            current <= previous || previous < epoch || !(hz >= 24 && hz <= 1000)) return timing;
        const auto a = preview.PlanningSamples();
        size_t i = 0;
        while (i < a.size() && a[i].pts != current) ++i;
        const double refresh = 1e7 / hz;
        // Require enough budget to interpolate even the shortest source
        // interval. Tighter grids price the shift in the path search below.
        if ((repeats || i < a.size()) && inputPeriod >= 1.95 * refresh && inputPeriod <= 800'000 &&
            repeats <= 2 && std::abs(current - previous - inputPeriod * (repeats + 1)) <= inputPeriod/12) {
            const auto chosen = MotionSlot(preview, i, current, anchor, epoch, refresh, inputPeriod, repeats, limit, decodedMean);
            if (chosen >= 0) {
                if (plannedAhead && i < a.size()) *plannedAhead = unsigned(a.size()-i-1);
                lastSlot_ = chosen;
                slots_ = unsigned(chosen-anchor);
                lastPresentationPts_ = epoch + std::llround(chosen*refresh);
                return {timing.previous,lastPresentationPts_,slots_};
            }
        }
        if (!count_ || i + 2 >= a.size() || a[i].delta < 0 || a[i].delta > 40) return timing;
        constexpr double weak = CadencePreview::Weak;
        bool evidence = repeats || a[i].delta < weak;
        // Only plan over a contiguous, stable source grid. Keep the original
        // timing policy for edits, long stills, VFR transitions and short tails.
        for (size_t j = i+1; j < a.size(); ++j) {
            if (std::abs(a[j].pts - a[j-1].pts - inputPeriod) > inputPeriod/12 ||
                a[j].delta > 40 || a[j].delta < 0 ||
                (a[j].delta < weak && a[j-1].delta < weak)) return timing;
            evidence |= a[j].delta < weak;
        }
        if (!evidence) return timing;

        // At most three grid points within one refresh of each PTS. Merge paths
        // ending at the same two points. Only the first choice is committed.
        struct Path { int64_t end, first; unsigned step; double cost; Forecast path{}; };
        std::array<Path,9> states{}, next{};
        states[0] = {anchor,-1,prior,0};
        unsigned n = 1, stage = 0;
        auto previousCenter = std::llround(double(previous - epoch) / refresh);
        for (size_t j = i; j < a.size(); ++j) {
            if (j != i && a[j].delta < weak) continue;
            const double t = double(a[j].pts - epoch) / refresh;
            const auto center = std::llround(t);
            // Price only the extra error beyond unavoidable PTS rounding.
            // Use nominal spans so candidates cannot lower their own price.
            // Cap at one step-change cost to protect smooth fractional grids.
            size_t after = j + 1;
            while (after < a.size() && a[after].delta < weak) ++after;
            double penalty = 0.;
            if (after < a.size() && a[j].delta >= weak) {
                const auto following = std::llround(double(a[after].pts - epoch) / refresh);
                penalty = (std::min)(1., ShiftPenalty(a[j].delta, a[after].delta,
                    (std::min)(center - previousCenter, following - center)));
            }
            previousCenter = center;
            unsigned m = 0;
            for (unsigned k = 0; k < n; ++k) {
                const auto& p = states[k];
                for (auto q = center - 1; q <= center + 1; ++q) {
                    if (std::abs(q-t) > 1.0000001 || q <= p.end || q-p.end > limit) continue;
                    const auto step = unsigned(q-p.end);
                    const double change = p.step ? double(step)-p.step : 0;
                    const double extra = j == i && !repeats && a[i].delta < weak ? 10.*(step-1) : 0.;
                    const double displacement = (t-q)*(t-q);
                    const double cost = p.cost + displacement + change*change + extra
                        + penalty * (displacement - (t-center)*(t-center));
                    unsigned l = 0;
                    while (l < m && (next[l].end != q || next[l].step != step)) ++l;
                    if (l == m || cost < next[l].cost) {
                        if (l == m) ++m;
                        next[l] = {q,j == i ? q : p.first,step,cost,p.path};
                        if (stage < 3) {
                            next[l].path.steps[stage] = step;
                            next[l].path.samples[stage] = j;
                        }
                    }
                }
            }
            if (!m) return timing;
            ++stage;
            states = next;
            n = m;
        }
        const auto winner = std::min_element(states.begin(),states.begin()+n,
            [](const Path& a,const Path& b){return a.cost < b.cost;});
        const auto chosen = winner->first;
        // Preserve the planner's ordering and ties. Fall back only if its
        // winner would remove the generated slot reserved when B was skipped.
        if (reconstructing && chosen - anchor < 2) return timing;
        if (forecast && i >= 1 && stage >= 3) *forecast = winner->path;
        if (plannedAhead) *plannedAhead = unsigned(a.size()-i-1);
        lastSlot_ = chosen;
        slots_ = unsigned(chosen-anchor);
        lastPresentationPts_ = epoch + std::llround(chosen*refresh);
        return {timing.previous,lastPresentationPts_,slots_};
    }
};
} // namespace mfg
