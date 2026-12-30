#pragma once
#include <cmath>
#include <algorithm>

// Complementary FIR split. Match the matrix bank's 48/44100 s latency
// before taking the difference. No delay is added to side or front feeds.
class RearPhase {
    static constexpr int capacity=512;
    double taps[capacity]{};
    int delay=0,half=0,pos=0;
    double fraction=0;
    struct History { double direct[capacity],delta[capacity]; } history[2]{};
    double channel(History& h,double c,double matrix){
        h.direct[pos]=c;
        const int j=(pos+delay)%capacity;
        const double aligned=h.direct[j]+fraction*(h.direct[(j+1)%capacity]-h.direct[j]);
        h.delta[pos]=matrix-aligned;
        double low=0;
        for(int i=0;i<=2*half;++i)low+=taps[i]*h.delta[(pos+i)%capacity];
        // Preserve some of C's lateral cue below the crossover.
        return h.direct[(j+half)%capacity]*(1-fraction)+
               h.direct[(j+half+1)%capacity]*fraction+.90*low;
    }
public:
    void reset(){pos=0;for(auto& h:history)h={};}
    void configure(double rate){
        const double samples=48.*rate/44100.;
        delay=int(samples);fraction=samples-delay;
        half=int(std::ceil(18.*rate/44100.));
        constexpr double pi=3.141592653589793;
        double sum=0;
        for(int i=-half;i<=half;++i){
            const double x=2*pi*3600*i/rate;
            taps[i+half]=(i?std::sin(x)/x:1.)*(.5+.5*std::cos(pi*i/half));
            sum+=taps[i+half];
        }
        for(int i=0;i<=2*half;++i)taps[i]/=sum;
        reset();
    }
    void mix(double& l,double& r,double ml,double mr,double amount){
        pos=(pos+capacity-1)%capacity;
        l+=amount*(channel(history[0],l,ml)-l);
        r+=amount*(channel(history[1],r,mr)-r);
    }
};
