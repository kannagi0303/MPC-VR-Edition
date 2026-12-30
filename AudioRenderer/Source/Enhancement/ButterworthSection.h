#pragma once
#include <cmath>
struct ButterworthSection {
    double b0=0,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
    // Normalized second-order Butterworth sections.
    void tune(double hz, double rate, bool high) {
        const double k=std::tan(3.14159265358979323846*hz/rate);
        const double norm=1/(1+std::sqrt(2.)*k+k*k);
        b0=b2=(high?1:k*k)*norm;
        b1=(high?-2:2)*b0;
        a1=2*(k*k-1)*norm;
        a2=(1-std::sqrt(2.)*k+k*k)*norm;
    }
    double step(double x){
        const double y=b0*x+z1;
        z1=b1*x-a1*y+z2;
        z2=b2*x-a2*y;
        if(std::abs(z1)+std::abs(z2)<1e-25)z1=z2=0;
        return y;
    }
};
