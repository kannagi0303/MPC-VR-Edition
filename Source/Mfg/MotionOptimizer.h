// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MotionPlan.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace mfg {
namespace motion_search {
// Deltas are luma-change proxies for P->A, A->B, B->C, C->D.
// Neither a single busy region nor a sustained ramp should drive a shift.
inline double Agreement(const MotionWindow& w, double threshold)
{
    if (w.steps[1] == w.steps[2]) return 0.;
    bool rising = true, falling = true;
    for (unsigned i = 0; i < 4; ++i) {
        if (!w.steps[i] || w.steps[i] > 3 || !(w.delta[i] >= .20 && w.delta[i] <= 24.) ||
            !std::isfinite(w.pts[i]) || (i && w.pts[i] <= w.pts[i-1])) return 0.;
        if (i) {
            rising &= w.delta[i] > w.delta[i-1];
            falling &= w.delta[i] < w.delta[i-1];
        }
    }
    if (rising || falling) return 0.;
    const double change = std::log(w.delta[1] / w.steps[1]) - std::log(w.delta[2] / w.steps[2]);
    if (std::abs(change) < threshold) return 0.;
    unsigned active = 0, agree = 0;
    for (unsigned i = 0; i < 32; ++i) {
        const double a = w.cells[1][i], b = w.cells[2][i];
        if (!(a > .6 && b > .6)) continue;
        ++active;
        if ((a / w.steps[1] - b / w.steps[2]) * change > 0.) ++agree;
    }
    return active >= 4 && agree * 10 >= active * 7 ? double(agree) / active : 0.;
}

struct Shifts {
    double values[4]{};
    unsigned count = 1; // Always include the unshifted position.

    explicit Shifts(double target)
    {
        for (const double gain : {.45, .75, 1.}) {
            const double shift = std::nearbyint(std::clamp(target * gain, -.44, .44) * 1000.) / 1000.;
            if (std::abs(shift) >= .12 && shift != values[count-1]) values[count++] = shift;
        }
    }
};

// For each K <= 6 the allowed phase error is less than half the distance
// between two NGX phases, so each slot has at most one admissible index.
// Cache log increments within a span. The first step may also include
// displacement carried over from an undisplayed reference.
struct Choice {
    MotionPlan plan{};
    double logStep[6]{};
};
struct Options {
    Choice values[6]{};
    unsigned count = 0;

    void Collect(const MotionWindow& w, unsigned j, double a, double b, bool unchanged)
    {
        const int first = int(std::floor(a)) + 1;
        const int end = int(std::ceil(b));
        const bool original = b == end;
        if (end <= first && !original) return;
        const unsigned minK = unsigned(end - first) + 1;
        const unsigned maxK = unchanged ? w.steps[j+1] : (std::min)(6u, w.limit);
        for (unsigned k = minK; k <= maxK; ++k) {
            Choice option;
            auto& p = option.plan;
            p.multiplier = k;
            unsigned prior = 0;
            for (int slot = first; slot < end; ++slot) {
                const double goal = (slot - a) / (b - a);
                const unsigned phase = unsigned(std::floor(goal * k + .5));
                const double alpha = double(phase) / k;
                const double media = w.pts[j] + (w.pts[j+1] - w.pts[j]) * alpha;
                if (phase <= prior || phase >= k || std::abs(alpha - goal) > .072 ||
                    std::abs(media - slot) > 1.000001) break;
                p.phase[p.count] = phase;
                p.alpha[p.count] = float(alpha);
                p.due[p.count++] = slot;
                prior = phase;
            }
            if (p.count != minK - 1) continue;
            if (original) {
                p.phase[p.count] = 0;
                p.alpha[p.count] = 1.f;
                p.due[p.count++] = end;
            }
            double last = 0.;
            for (unsigned f = 0; f < p.count; ++f) {
                const double alpha = p.phase[f] ? double(p.phase[f]) / k : 1.;
                const double pos = w.delta[j+1] * alpha;
                option.logStep[f] = std::log(pos - last);
                last = pos;
            }
            values[count++] = option;
            if (minK == 1) break; // Only the original, no benefit from a larger K.
        }
    }
};

inline double Score(const MotionWindow& w, const Choice* const path[3],
                    double previous, double slope, double cost)
{
    double peak = 0., priorChange = 0., carry = 0.;
    for (unsigned j = 0; j < 3; ++j) {
        const auto& option = *path[j];
        const auto& p = option.plan;
        for (unsigned f = 0; f < p.count; ++f) {
            double step = option.logStep[f];
            if (!f && carry > 0.) {
                const double alpha = p.phase[0] ? double(p.phase[0]) / p.multiplier : 1.;
                step = std::log(carry + w.delta[j+1] * alpha);
            }
            const double change = step - previous - slope;
            const double mag = std::abs(change);
            const double capped = (std::min)(mag, 1.2);
            cost += capped * capped;
            peak = (std::max)(peak, mag);
            if (j || f) cost += .15 * (change - priorChange) * (change - priorChange);
            previous = step;
            priorChange = change;
        }
        const unsigned last = p.phase[p.count-1];
        carry = last ? w.delta[j+1] * (1. - double(last) / p.multiplier) : 0.;
    }
    return cost + .28 * peak * peak;
}
} // namespace motion_search

// Optical flow can synthesize fractional phases directly. The caller owns
// the already committed shift of A and quantizes the new A->B phases.
inline double FlowShift(const MotionWindow& w)
{
    if (!motion_search::Agreement(w, .38 * std::log(2.))) return 0.;
    const double target = (w.steps[1] + w.steps[2]) * w.delta[1] /
                          (w.delta[1] + w.delta[2]) - w.steps[1];
    const double offset = w.pts[1] - w.steps[1];
    if (std::abs(offset) > 1.000001) return 0.;
    const double shift = std::clamp(std::clamp(.66 * target, -.40, .40), offset - 1., offset + 1.);
    return std::abs(shift) >= .16 ? shift : 0.;
}

// A and D remain pinned. If C is also pinned the third span is scored for
// its boundary only, leaving it available to the next planning window.
inline unsigned OptimizeMotion(const MotionWindow& w, MotionPlan* plans)
{
    using namespace motion_search;
    const double agreement = Agreement(w, .27);
    if (!plans || !agreement || w.limit < 2 || w.steps[1] > w.limit ||
        w.steps[2] > w.limit || w.steps[3] > w.limit) return 0;
    double rel[4];
    for (unsigned i = 0; i < 4; ++i) rel[i] = std::log(w.delta[i]);
    const auto range = std::minmax_element(rel, rel + 4);
    const bool wide = *range.second - *range.first > .85;
    double gradients[] = {rel[1]-rel[0], rel[2]-rel[1], rel[3]-rel[2]};
    std::sort(gradients, gradients + 3);
    const double slope = wide ? 0. : std::clamp(gradients[1], -.14, .14);
    const double weight = (agreement - .5) * 2. * (wide ? .75 : 1.);
    const double m1 = w.delta[1], m2 = w.delta[2] / std::exp(slope);
    const double total = m1 + m2 + w.delta[3] / std::exp(2. * slope);
    const unsigned length = w.steps[1] + w.steps[2] + w.steps[3];
    const double db = m1 / total * length - w.steps[1];
    const double dc = db + (m2 / total * length - w.steps[2]);
    const Shifts first(db * weight), second(w.steps[2] == w.steps[3] ? 0. : dc * weight);
    if (first.count == 1 && second.count == 1) return 0;
    const double fraction = w.previousFraction > 0. && w.previousFraction <= 1.
                          ? w.previousFraction : 1. / w.steps[0];
    const double previous = std::log(w.delta[0] * fraction);
    double baseline = 0., best = 0.;
    unsigned selected = 0;
    MotionPlan winner[3]{};
    for (unsigned i = 0; i < first.count; ++i) {
        for (unsigned j = 0; j < second.count; ++j) {
            const double b = first.values[i], c = second.values[j];
            const bool reference = !i && !j;
            const double u[] = {0., w.steps[1] + b, w.steps[1] + w.steps[2] + c, double(length)};
            Options spans[3];
            for (unsigned k = 0; k < 3; ++k) {
                if (std::abs(w.pts[k] - u[k]) > 1.000001 ||
                    std::abs(w.pts[k+1] - u[k+1]) > 1.000001) break;
                spans[k].Collect(w, k, u[k], u[k+1], reference || (!j && k == 2));
                if (!spans[k].count) break;
            }
            if (!spans[2].count) {
                if (reference) return 0;
                continue;
            }
            for (unsigned x = 0; x < spans[0].count; ++x)
            for (unsigned y = 0; y < spans[1].count; ++y)
            for (unsigned z = 0; z < spans[2].count; ++z) {
                const Choice* path[] = {&spans[0].values[x], &spans[1].values[y], &spans[2].values[z]};
                const double work = double(path[0]->plan.multiplier) + path[1]->plan.multiplier
                                  + path[2]->plan.multiplier - length;
                const double score = Score(w, path, previous, slope * 3. / length,
                                           .018 * work + .06 * (b*b + c*c));
                if (reference) baseline = best = score;
                else if (score < best) {
                    best = score;
                    selected = j ? 3 : 2;
                    for (unsigned f = 0; f < selected; ++f) winner[f] = path[f]->plan;
                }
            }
        }
    }
    if (!selected || best > .84 * baseline || baseline - best < .06) return 0;
    for (unsigned i = 0; i < selected; ++i) plans[i] = winner[i];
    return selected;
}
} // namespace mfg
