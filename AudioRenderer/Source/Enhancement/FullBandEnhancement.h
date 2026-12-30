#pragma once
#include <algorithm>
#include <cmath>
#include "ButterworthSection.h"
#include "../Calibration/DriverResponse.h"

// Parallel, stereo-linked synthesis. The original samples retain their timing.
class FullBandEnhancement {
    struct Channel {
        ButterworthSection low,high,limit,dc;
        void tune(double fs,double bottom,double top){
            high.tune(bottom,fs,true);
            low.tune(top,fs,false);
            limit.tune(top,fs,false);
            dc.tune(bottom*1.55,fs,true);
        }
        double source(double x){return limit.step(low.step(high.step(x)));}
        void reset(){
            for(auto f:{&low,&high,&limit,&dc})f->z1=f->z2=0;
        }
    };
    struct Harmonics {
        Channel l,r;
        double peak=0;
        void tune(double fs,double bottom,double top){
            l.tune(fs,bottom,top);r.tune(fs,bottom,top);
        }
        void reset(){l.reset();r.reset();peak=0;}
        void add(double a,double b,double decay,double mix,double& left,double& right){
            const double x=l.source(a),y=r.source(b);
            peak=std::max({peak*decay,std::abs(x),std::abs(y)});
            if(peak<1e-20)peak=0;
            // Separate squaring gave Mid = M*M + S*S: even pure Side
            // produced a centered harmonic. Drive both channels with M
            // instead, giving wet Mid = M*M and wet Side = M*S.
            // Recombine before DC rejection to keep single-sided input isolated.
            const double mid=(x+y)*.5;
            const double side=(x-y)*.5;
            const double drive=mid/(peak+.003);
            const double wetMid=mid*drive,wetSide=side*drive;
            left+=mix*l.dc.step(wetMid+wetSide);
            right+=mix*r.dc.step(wetMid-wetSide);
        }
    } foundation,body,air;
    struct Detail {
        ButterworthSection band,treble;
        void tune(double fs){
            band.tune(1800,fs,false);
            band.b0=(1-band.a2)*.5;
            band.b1=0;band.b2=-band.b0;
            treble.tune(8000,fs,true);
        }
        void reset(){band.z1=band.z2=treble.z1=treble.z2=0;}
    } left,right;
    double slow=0,fast=0,bright=0,attack=0,release=0,decay=0;
    double bassAmount=0,airAmount=0;
    static void follow(double& v,double x,double k){
        v+=(x-v)*k;
        if(v<1e-20)v=0;
    }
public:
    void placement(const SpeakerLayout& layout){
        // Use one conservative stereo weight. Never invert a predicted null.
        double largest=0;
        for(DWORD i=0;i<layout.count;++i)largest=std::max(largest,layout.diameter[i]);
        bassAmount=.11+.07*std::clamp((24.-largest)/18.,0.,1.);
        const DriverResponse response(layout);
        const double loss=-.5*(response.relativeDb(9000,0)+response.relativeDb(9000,1));
        airAmount=.14+.04*std::clamp(loss/10.,0.,1.);
    }
    void configure(double fs,const SpeakerLayout& layout){
        foundation.tune(fs,60,130);
        body.tune(fs,175,450);
        // Keep the second harmonic comfortably below Nyquist even at 32 kHz.
        air.tune(fs,3700,std::min(6800.,fs*.15));
        left.tune(fs);right.tune(fs);
        attack=1-std::exp(-1/(fs*.004));
        release=1-std::exp(-1/(fs*.105));
        decay=std::exp(-1/(fs*.085));
        placement(layout);reset();
    }
    void reset(){
        foundation.reset();body.reset();air.reset();left.reset();right.reset();
        slow=fast=bright=0;
    }
    void process(double a,double b,double amount,double& l,double& r){
        const double x=left.band.step(a),y=right.band.step(b);
        const double presence=std::max(std::abs(x),std::abs(y));
        const double hf=std::max(std::abs(left.treble.step(a)),std::abs(right.treble.step(b)));
        follow(fast,presence,attack);follow(slow,presence,release);
        follow(bright,hf,hf>bright?attack:release);
        const double tail=std::clamp((slow-fast)/(slow+.002),0.,1.);
        const double detail=(.055+.19*tail)*fast/(fast+.0004);
        double dl=detail*x,dr=detail*y;
        foundation.add(a,b,decay,bassAmount,dl,dr);
        body.add(a,b,decay,.095,dl,dr);
        const double space=(slow+.001)/(slow+.001+3*bright);
        air.add(a,b,decay,airAmount*space,dl,dr);
        // Reserve headroom by reducing the added signal alone, never the dry path.
        const double wet=amount*std::clamp((1.-std::max(std::abs(l),std::abs(r)))*4.,0.,1.);
        l+=wet*dl;r+=wet*dr;
    }
};
