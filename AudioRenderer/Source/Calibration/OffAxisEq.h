#pragma once
#include "DriverResponse.h"
#include "PeakingSection.h"

// Approximate direct sound only. Independent L/R filters and exact frequency response for the preview.
class OffAxisEq {
    static constexpr double pi=3.141592653589793;
    static constexpr int count=4;
    PeakingSection peaks[2][count];
    double sampleRate=48000;
public:
    void reset(){
        for(auto& bank:peaks)for(auto& p:bank)p.state={};
    }
    void configure(double rate,const SpeakerLayout& layout){
        reset();
        sampleRate=rate;
        DriverResponse model(layout);
        constexpr double hz[count]={500,1600,3000,6000};
        for(int ch=0;ch<2;++ch){
            double db[count],sum=0;
            for(int i=0;i<count;++i){
                const double confidence=0.5*std::min(1.,3000./hz[i]);
                db[i]=std::clamp(-model.relativeDb(hz[i],ch)*confidence,0.,2.5);
                sum+=db[i];
            }
            const double scale=2.5/std::max(2.5,sum);
            for(int i=0;i<count;++i)peaks[ch][i].tune(hz[i],db[i]*scale,rate);
        }
    }
    double gainDb(double hz,int ch) const {
        // Evaluate H(z) on the unit circle after multiplying by z.
        const double w=2*pi*hz/sampleRate, c=std::cos(w), s=std::sin(w);
        double gain=0;
        for(const auto& p:peaks[ch]){
            const double nr=(p.b0+p.b2)*c+p.b1, ni=(p.b0-p.b2)*s;
            const double dr=(1+p.a2)*c+p.b1, di=(1-p.a2)*s;
            gain+=10*std::log10((nr*nr+ni*ni)/(dr*dr+di*di));
        }
        return gain;
    }
    double delta(double x,int channel){
        double y=x;
        for(auto& p:peaks[channel])y=p.step(y);
        return y-x;
    }
};
