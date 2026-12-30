// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace mfg {
// Phase 0 is the source, j > 0 selects generated surface j-1.
// Optimizer deadlines are relative grid positions until committed by MotionTimeline.
struct MotionPlan {
    unsigned multiplier = 0, count = 0;
    unsigned phase[6]{};
    float alpha[6]{};
    int64_t due[6]{};
};

struct MotionWindow {
    unsigned steps[4]{};
    double delta[4]{}, cells[4][32]{}, pts[4]{};
    double previousFraction = 0;
    unsigned limit = 6;
};
}
