#pragma once
#include "../Calibration/SpeakerLayout.h"
#include "CinematicBass.h"
#include "FullBandEnhancement.h"

class VirtualBass {
    struct Band {
        ButterworthSection high,low,stop;
        double peak=0;
        void tune(double fs,double bottom,double top){
            high.tune(bottom,fs,true);
            low.tune(top,fs,false);
            stop.tune(top,fs,false);
        }
        double harmonics(double mid,double decay){
            const double x=stop.step(low.step(high.step(mid)));
            peak=std::max(std::abs(x),peak*decay);
            if(peak<1e-12){peak=0;return 0;}
            // T2 and T3. Omit the T2 constant and remove DC after combining.
            const double u=x/peak;
            const double gate=peak/(peak+.002);
            return gate*x*(.32*u+.08*(4*u*u-3));
        }
        void reset(){peak=high.z1=high.z2=low.z1=low.z2=stop.z1=stop.z2=0;}
    } deep,upper;
    ButterworthSection dc,top;
    double decay=0;
public:
    void configure(double fs){
        deep.tune(fs,19,35);
        upper.tune(fs,35,55);
        dc.tune(50,fs,true);
        top.tune(175,fs,false);
        decay=std::exp(-10/fs);
    }
    void reset(){
        deep.reset();upper.reset();
        dc.z1=dc.z2=top.z1=top.z2=0;
    }
    double step(double mid){
        return top.step(dc.step(deep.harmonics(mid,decay)+upper.harmonics(mid,decay)));
    }
};

class TransientEnhancement {
    struct Channel {
        ButterworthSection hp,lp;
        void tune(double fs){hp.tune(90,fs,true);lp.tune(3500,fs,false);}
        double step(double x){return lp.step(hp.step(x));}
        void reset(){hp.z1=hp.z2=lp.z1=lp.z2=0;}
    } left,right;
    double attack=0,release=0,average=0,rise=0,fall=0;
    double fast=0,slow=0,onset=0;
    static void follow(double& state,double target,double k){
        state+=k*(target-state);
        if(state<1e-24)state=0;
    }
public:
    void configure(double fs){
        auto k=[fs](double ms){return 1-std::exp(-1000/(fs*ms));};
        left.tune(fs);right.tune(fs);
        attack=k(.7);release=k(40);average=k(20);rise=k(.5);fall=k(8);
    }
    void reset(){left.reset();right.reset();fast=slow=onset=0;}
    void process(double& l,double& r,double strength){
        const double a=left.step(l),b=right.step(r);
        const double peak=std::max(std::abs(a),std::abs(b));
        follow(fast,peak,peak>fast?attack:release);
        follow(slow,fast,average);
        const double target=std::clamp(((fast-slow)/(fast+.001)-.12)/.65,0.,1.);
        follow(onset,target,target>onset?rise:fall);
        const double gain=.16*strength*onset;
        l+=gain*a;r+=gain*b;
    }
};

class AudioEnhancement {
    friend struct AudioStatusProbe;
    struct Mix {
        double value=0,target=0,increment=0;
        int remaining=0;
        void set(double next,int frames){
            if(next==target && frames)return;
            remaining=frames;
            target=next;
            if(frames)increment=(target-value)/frames;
            else value=target;
        }
        double step(){
            if(remaining)value=--remaining?value+increment:target;
            return value;
        }
    } cinemaMix,bassMix,attackMix,fullMix;
    FullBandEnhancement full;
    CinematicBass cinema;
    VirtualBass bass;
    TransientEnhancement transient;
    int fade=0;
public:
    void set(const PlaybackSettings& settings){
        full.placement(settings.layout);
        setLevels(settings.effects,settings.fullBand());
    }
    // A level change only needs the existing ramps, not a new driver response.
    void setLevels(const EnhancementSettings& e,EffectLevel harmonics){
        if(!fullMix.value && harmonics.gain()>0)full.reset();
        fullMix.set(harmonics.gain(),fade);
        cinemaMix.set(e.cinema.gain(),fade);
        bassMix.set(e.virtualBass.gain(),fade);
        attackMix.set(e.transient.gain(),fade);
    }
    void configure(double fs,const PlaybackSettings& e){
        full.configure(fs,e.layout);
        cinema.configure(fs);bass.configure(fs);transient.configure(fs);
        fade=0;set(e);fade=int(fs*.020);
    }
    void reset(){cinema.reset();bass.reset();transient.reset();full.reset();}
    // Parallel detectors stay warm across Apply. Never analyze generated bass.
    double process(double& l,double& r){
        const double mid=(l+r)*.5;
        const double a=l,b=r;
        transient.process(l,r,attackMix.step());
        const double mix=fullMix.step();
        if(mix>0)full.process(a,b,mix,l,r);
        return cinema.step(mid)*cinemaMix.step()+bass.step(mid)*bassMix.step();
    }
};
