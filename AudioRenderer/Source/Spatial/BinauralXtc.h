#pragma once
#include <array>
#include "SpatialBandPass.h"
#include "../Calibration/SpeakerLayout.h"

// Partial transaural playback. The direct samples stay on the original clock.
// Approximate (I+C)^-1 by I-C+C^2, never feed output back into the filter.
class BinauralXtc {
    struct Path {
        SpatialBandPass pass[3];
        double gain[3]{};
        std::array<double,256> history{};
        unsigned cursor=0,whole=0;
        double fraction=0;

        void reset(){
            for(auto& p:pass)p.reset();
            history.fill(0);
            cursor=0;
        }
        void tune(double rate,double delay,double fundamental,double strength){
            reset();
            const double samples=std::clamp(rate*delay,1.,254.);
            whole=static_cast<unsigned>(samples);
            fraction=samples-whole;
            constexpr double q[]={1.15,2.6,4.};
            constexpr double amount[]={0.28,0.14,0.06};
            for(int i=0;i<3;++i){
                // Odd quarter periods avoid the worst free-field inversion peaks.
                const double hz=(2*i+1)*fundamental;
                const double taper=std::clamp((4000.-hz)/500.,0.,1.);
                gain[i]=strength*amount[i]*taper;
                pass[i].tune(std::min(4000.,hz),q[i],rate);
            }
        }
        double step(double x){
            double cancellation=0;
            for(int i=0;i<3;++i)
                if(gain[i]>0)cancellation+=gain[i]*pass[i].step(x);
            history[cursor&255]=cancellation;
            const unsigned n=cursor-whole;
            ++cursor;
            return history[n&255]*(1-fraction)+history[(n-1)&255]*fraction;
        }
    };
    Path first[2],second[2];
    bool active=false;
public:
    void reset(){
        for(auto& path:first)path.reset();
        for(auto& path:second)path.reset();
    }
    void configure(double rate,const SpeakerLayout& layout){
        reset();
        active=false;
        constexpr double halfHead=8.75; // cm, same assumed ear spacing as SpatialCues
        double nearPath[2],farPath[2];
        for(int i=0;i<2;++i){
            nearPath[i]=std::hypot(layout.across(i)-halfHead,layout.forward(),layout.earHeight);
            farPath[i]=std::hypot(layout.across(i)+halfHead,layout.forward(),layout.earHeight);
        }
        // For L -> right ear, align the cancelling R speaker to that same ear.
        const double delay[]={(farPath[0]-nearPath[1])/34300.,(farPath[1]-nearPath[0])/34300.};
        const double shortest=std::min(delay[0],delay[1]);
        if(shortest<=0)return; // Outside the causal listening region.
        const double fundamental=0.5/(delay[0]+delay[1]);
        const double focus=std::clamp(shortest/0.0002,0.,1.)*
            std::clamp(1.-std::abs(layout.offset)/halfHead,0.,1.);
        if(focus<=0 || fundamental>=4000)return;
        for(int i=0;i<2;++i){
            const double strength=focus*nearPath[1-i]/farPath[i];
            first[i].tune(rate,delay[i],fundamental,strength);
            second[i].tune(rate,delay[i],fundamental,strength);
        }
        active=true;
    }
    void apply(double& l,double& r){
        if(!active)return;
        const double toRight=first[0].step(l);
        const double toLeft=first[1].step(r);
        l+=second[1].step(toRight)-toLeft;
        r+=second[0].step(toLeft)-toRight;
    }
};
