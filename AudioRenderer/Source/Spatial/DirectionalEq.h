#pragma once
#include <cmath>

// Relative spectral cues on the same-side direct and opposite-side
// residual feeds. These are speaker signals, not isolated ear signals.
class DirectionalEq {
    #include "DirectionalEq.inc"
    #include "HumanRearEq.inc"
    struct Peak {
        double b0=1,b2=0,a1=0,a2=0,s1=0,s2=0;
        void set(double rate,double center,double db){
            const double w=6.283185307179586*center/rate;
            const double alpha=std::sin(w)/(2*2.8),a=std::pow(10.,db/40.);
            const double norm=1./(1+alpha/a);
            b0=(1+alpha*a)*norm;b2=(1-alpha*a)*norm;
            a1=-2*std::cos(w)*norm;a2=(1-alpha/a)*norm;
        }
        double run(double x){
            const double y=b0*x+s1;
            s1=a1*(x-y)+s2;s2=b2*x-a2*y;
            return y;
        }
    } peaks[2][2][9];
public:
    void configure(double rate,bool discreteBack,bool human=false){
        const auto& levels=human?humanEq:gain;
        for(auto& channel:peaks)for(int ear=0;ear<2;++ear)
            for(int i=0;i<9;++i)channel[ear][i].set(rate,hz[i],levels[discreteBack?1:0][ear][i]);
    }
    void reset(){
        for(auto& channel:peaks)for(auto& bank:channel)for(auto& p:bank)p.s1=p.s2=0;
    }
    double apply(int channel,int ear,double x){
        // Silence after isolated channel calls must not leave subnormal IIR tails.
        if(std::abs(x)<1e-25)x=0;
        for(auto& p:peaks[channel][ear]){
            if(x==0 && std::abs(p.s1)<1e-25 && std::abs(p.s2)<1e-25){
                p.s1=p.s2=0;
                continue;
            }
            x=p.run(x);
        }
        return x;
    }
};
