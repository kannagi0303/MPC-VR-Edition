#pragma once
#include <cmath>

struct PeakingSection {
    static constexpr double pi=3.141592653589793;
    double b0=1,b1=0,b2=0,a2=0;
    struct State {double z1=0,z2=0;} state;
    void tune(double hz,double db,double rate,double q=1.25){
        const double w=2*pi*hz/rate, a=std::pow(10.,db/40);
        const double alpha=std::sin(w)/(2*q), norm=1/(1+alpha/a);
        b0=(1+alpha*a)*norm;
        b1=-2*std::cos(w)*norm; // a1 equals b1
        b2=(1-alpha*a)*norm;
        a2=(1-alpha/a)*norm;
    }
    double step(double x){
        auto& s=state;
        const double y=b0*x+s.z1;
        s.z1=b1*(x-y)+s.z2;
        s.z2=b2*x-a2*y;
        if(std::abs(s.z1)<1e-24)s.z1=0;
        if(std::abs(s.z2)<1e-24)s.z2=0;
        return y;
    }
};
