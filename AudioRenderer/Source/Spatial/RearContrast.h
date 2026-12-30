#pragma once
#include "../Calibration/PeakingSection.h"
#include <algorithm>

// F + pre-matrix rear contrast. One envelope for both channels so that
// softening an attack doesn't change the instantaneous stereo balance.
class RearContrast {
    PeakingSection filters[2][5];
    double fast=0,slow=0,soft=0;
    double attack=0,release=0,average=0,rise=0,fall=0;
    static void follow(double& value,double target,double k){
        value+=k*(target-value);
        if(value<1e-24)value=0;
    }
public:
    void reset(){
        for(auto& bank:filters)for(auto& filter:bank)filter.state={};
        fast=slow=soft=0;
    }
    void configure(double rate){
        for(auto& bank:filters){
            bank[0].tune(500,-2.,rate,1.6);
            bank[1].tune(1000,3.5,rate,1.55);
            bank[2].tune(2000,-.8,rate,1.8);
            bank[3].tune(3700,-5.8,rate,1.45);
            bank[4].tune(6100,-3.2,rate,3.2);
        }
        auto k=[rate](double ms){return 1-std::exp(-1000./(ms*rate));};
        attack=k(.35);release=k(25);average=k(22);rise=k(.4);fall=k(10);
        reset();
    }
    void apply(double& l,double& r,double mix){
        const double peak=std::max(std::abs(l),std::abs(r));
        follow(fast,peak,peak>fast?attack:release);
        follow(slow,fast,average);
        const double onset=std::clamp(((fast-slow)/(fast+.001)-.18)/.65,0.,1.);
        follow(soft,onset,onset>soft?rise:fall);
        // -1.5 dB trim, with up to another 2.5 dB on attacks only.
        const double gain=.8413951416451951*(1-.25*soft);
        double a=l,b=r;
        for(auto& filter:filters[0])a=filter.step(a);
        for(auto& filter:filters[1])b=filter.step(b);
        l+=mix*(a*gain-l);r+=mix*(b*gain-r);
    }
};
