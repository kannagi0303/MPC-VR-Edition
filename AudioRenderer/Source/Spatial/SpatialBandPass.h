#pragma once
#include <cmath>

// Unity peak bandpass (Audio EQ Cookbook).
struct SpatialBandPass {
    double b=0,a1=0,a2=0,z1=0,z2=0;
    void tune(double hz,double q,double rate){
        const double w=6.283185307179586*hz/rate;
        const double alpha=std::sin(w)/(2*q);
        b=alpha/(1+alpha);
        a1=-2*std::cos(w)/(1+alpha);
        a2=(1-alpha)/(1+alpha);
    }
    void reset(){z1=z2=0;}
    double step(double x){
        const double bx=b*x, y=bx+z1;
        z1=z2-a1*y;
        z2=-bx-a2*y;
        if(std::abs(z1)<1e-24)z1=0;
        if(std::abs(z2)<1e-24)z2=0;
        return y;
    }
};
