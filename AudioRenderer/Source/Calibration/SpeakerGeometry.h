#pragma once
#include <algorithm>
#include <cmath>

#include "SpeakerLayout.h"
struct StageMix {
    double width=0, ambienceSide=0, crossMask=0, heightMask=0;
};

class SpeakerGeometry {
    static constexpr double maxSpread=0.52;
    static double panCorrection(const SpeakerLayout& layout){
        const double sinAngle=std::sin((layout.angle(0)+layout.angle(1))*0.5);
        // Blend only 30% of the sine-law adjustment towards +/-30 degrees.
        return 0.30*std::clamp(1-0.5/sinAngle,0.,1.);
    }
    struct LowPass {
        double a=0, state=0;
        void tune(double hz, double rate) {
            const double k=std::tan(3.141592653589793*hz/rate);
            a=k/(1+k);
        }
        double step(double x) {
            const double v=(x-state)*a;
            const double y=state+v;
            state=y+v;
            if(std::abs(state)<1e-24) state=0;
            return y;
        }
    };
    struct Bands {
        LowPass floor,ceiling,lower,upper;
        void tune(double rate){
            floor.tune(250,rate);
            ceiling.tune(8500,rate);
            lower.tune(750,rate);
            upper.tune(3200,rate);
        }
        void reset(){floor.state=ceiling.state=lower.state=upper.state=0;}
        void split(double x,double (&out)[3]){
            const double presence=ceiling.step(x-floor.step(x));
            out[0]=lower.step(presence);
            const double rest=presence-out[0];
            out[1]=upper.step(rest);
            out[2]=rest-out[1];
        }
    } midBands,sideBands;
    struct Estimate {
        double mm=0, ss=0, ms=0, gain=0;
    } bands[3];
    double tracking=0, open=0, close=0, pull=0;

    double adjust(Estimate& e,double m,double s) const {
        e.mm+=tracking*(m*m-e.mm);
        e.ss+=tracking*(s*s-e.ss);
        e.ms+=tracking*(m*s-e.ms);
        if(e.mm<1e-28)e.mm=0;
        if(e.ss<1e-28)e.ss=0;
        if(std::abs(e.ms)<1e-28)e.ms=0;
        const double power=e.mm+e.ss;
        if(power<1e-20){e={};return 0;}

        // Equivalent to |L^2-R^2| and 2LR normalized by total L/R power,
        // with averaging before normalization. Both matter for hard pans.
        const double imbalance=2*std::abs(e.ms)/power;
        const double correlation=(e.mm-e.ss)/power;
        const double direction2=imbalance*imbalance+correlation*correlation;
        const double t=std::clamp((direction2-0.20)/(0.96-0.20),0.,1.);
        const double focused=t*t*(3-2*t);
        const double spread=maxSpread*(1-focused)*std::clamp(1+correlation,0.,1.);
        // Smooth inward trim only for coherent intermediate pans.
        // 2*u*v <= u^2+v^2 <= 1. Mono and hard pans get zero trim.
        const double trim=pull*focused*2*imbalance*std::max(0.,correlation);
        const double target=spread-trim;
        e.gain+=(target<e.gain?close:open)*(target-e.gain);
        if(std::abs(e.gain)<1e-24)e.gain=0;
        return e.gain*s;
    }
public:
    void reset(){
        midBands.reset();
        sideBands.reset();
        for(auto& band:bands)band={};
    }
    void configure(double rate,const SpeakerLayout& layout){
        reset();
        midBands.tune(rate);
        sideBands.tune(rate);
        pull=panCorrection(layout);
        tracking=1-std::exp(-1/(0.030*rate));
        open=1-std::exp(-1/(0.020*rate));
        close=1-std::exp(-1/(0.004*rate));
    }
    StageMix step(double mid,double side,double separation){
        double m[3],s[3];
        midBands.split(mid,m);
        sideBands.split(side,s);
        StageMix mix;
        double mask[3];
        for(int i=0;i<3;++i){
            const double contribution=adjust(bands[i],m[i],s[i]);
            // Keep the physical pan correction and the ambience masks independent.
            mix.width+=bands[i].gain>0 ? contribution*separation : contribution;
            // Reuse the smoothed positive spread. Never reverberate inward trim.
            mask[i]=std::max(0.,bands[i].gain)/maxSpread;
            mix.ambienceSide+=mask[i]*s[i];
        }
        // The cancellation band straddles the 750 Hz split.
        mix.crossMask=std::min(mask[0],mask[1]);
        mix.heightMask=mask[2];
        return mix;
    }
};
