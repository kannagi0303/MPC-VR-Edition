#pragma once
#include <algorithm>
#include <cmath>
#include "ButterworthSection.h"

// One shared, phase-continuous bass voice. Only the detector sees filtered
// audio; the original waveform never passes through these filters.
class CinematicBass {
    static constexpr double pi=3.14159265358979323846;
    ButterworthSection highPass, lowPass, rejectVoice;

    struct State {
        double fast=0, slow=0, full=0, impact=0, level=0;
        double phase=0, hz=54, targetHz=54;
        int elapsed=0, previous=0, cooldown=0;
        bool negative=false, seen=false, stable=false;
    } s;

    double fs=0, fastK=0, slowK=0, attackK=0, releaseK=0, glideK=0;
    int maxPeriod=0, holdoff=0;
    static double unit(double x){return std::clamp(x,0.,1.);}
    static void follow(double& value,double target,double k){
        value+=k*(target-value);
        if(value<1e-24)value=0;
    }

    // Hysteresis and two consistent same-direction periods reject extra
    // crossings in a full mix. Never generate the raw divider square wave.
    void track(double x){
        if(++s.elapsed>maxPeriod){
            s.seen=s.stable=false;
            s.previous=s.elapsed=0;
        }
        const double threshold=0.003+0.17*s.fast;
        if(x < -threshold)s.negative=true;
        if(!s.negative || x<threshold)return;
        s.negative=false;
        const int period=s.elapsed;
        s.elapsed=0;
        const bool valid=s.seen && period>=fs/130. && period<=fs/76.;
        s.stable=valid && s.previous && std::abs(period-s.previous)<=0.15*s.previous;
        if(s.stable)s.targetHz=std::clamp(fs/(period+s.previous),38.,65.);
        s.previous=valid?period:0;
        s.seen=true;
    }
public:
    void reset(){
        s=State{};
        highPass.z1=highPass.z2=lowPass.z1=lowPass.z2=rejectVoice.z1=rejectVoice.z2=0;
    }
    void configure(double rate){
        fs=rate;
        highPass.tune(53,rate,true);
        lowPass.tune(128,rate,false);
        rejectVoice.tune(155,rate,false);
        auto coefficient=[rate](double ms){return 1-std::exp(-1000/(ms*rate));};
        fastK=coefficient(5);
        slowK=coefficient(75);
        attackK=coefficient(4);
        releaseK=coefficient(44);
        glideK=coefficient(12);
        maxPeriod=static_cast<int>(std::ceil(rate/70.));
        holdoff=static_cast<int>(0.095*rate);
        reset();
    }
    double step(double mid){
        const double x=rejectVoice.step(lowPass.step(highPass.step(mid)));
        follow(s.fast,std::abs(x),fastK);
        follow(s.full,std::abs(mid),fastK);
        follow(s.slow,s.fast,slowK);
        track(x);

        // Weight low-dominant events. Do not sustain the initial impact
        // on a long note. Use one oscillator so the two envelopes cannot beat.
        const double weight=unit((s.fast-0.006)*35)*unit((s.fast-0.25*s.full)/(0.012+0.42*s.full));
        const double onset=(std::max)(0.,s.fast-1.45*s.slow-0.006);
        if(s.cooldown>0)--s.cooldown;
        if(!s.cooldown && onset*weight>0.009){
            s.cooldown=holdoff;
            if(!s.stable)s.targetHz=54;
            if(s.level<0.0001)s.phase=0;
        }
        // Capture the first 20 ms of the rise, then let the level ring out.
        if(s.cooldown>holdoff-static_cast<int>(0.020*fs))
            s.impact=(std::max)(s.impact,onset*weight);
        else s.impact=0;
        const double sub=s.stable?0.32*weight*s.fast:0.;
        const double drive=(std::max)(0.66*s.impact,sub);
        const double target=drive/(1+drive/0.16);
        follow(s.level,target,target>s.level?attackK:releaseK);
        s.hz+=glideK*(s.targetHz-s.hz);
        if(s.level<1e-9)return 0;
        s.phase+=2*pi*s.hz/fs;
        if(s.phase>=2*pi)s.phase-=2*pi;
        return s.level*std::sin(s.phase);
    }
};
