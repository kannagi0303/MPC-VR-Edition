#pragma once
#include <algorithm>
#include <cmath>

namespace EarKernels {
#include "EarTarget.inc"
// Band-limited interpolation for synthetic fractional arrival times.
inline float resample(const float* h,double x,double step){
    constexpr double pi=3.141592653589793;
    const double cutoff=std::min(1.,1./step);
    double value=0;
    for(int j=std::max(0,int(x)-11);j<=std::min(127,int(x)+12);++j){
        const double t=pi*(x-j);
        const double kernel=std::abs(t)<1e-9?cutoff:std::sin(t*cutoff)/t;
        value+=h[j]*kernel*(.5+.5*std::cos(t/12));
    }
    return float(value*step);
}
}
