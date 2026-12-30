#pragma once
#include "../Calibration/SpeakerLayout.h"
#include "DirectionalEq.h"

// Encode one surround pair into ordinary stereo before the speaker DSP.
// Targets are perceptual cues, not measured room or listener responses.
class SpatialDownmix {
    struct Path {
        static constexpr int size=4096;
        float ring[size]{};
        double slow=0,fast=0,z1=0,z2=0;
        double width=0,delay=0,targetWidth=0,targetDelay=0;
        void clear(){
            std::fill_n(ring,size,0.f);
            slow=fast=z1=z2=0;
            width=targetWidth;delay=targetDelay;
        }
    } path[2];
    int pos=0;
    double lo=0,hi=0,slew=0,depth=0,b0=0,a1=0,a2=0;
public:
    void reset(){pos=0;for(auto& p:path)p.clear();}
    void configure(double rate,const SpeakerLayout& layout,double azimuth){
        constexpr double pi=3.141592653589793;
        // Progressive presence dip for back vs side, retaining treble.
        depth=(azimuth-90.)/55.;
        const double w=2*pi*(4200.-1200.*depth)/rate;
        const double alpha=std::sin(w)*.55;
        b0=alpha/(1+alpha);a1=-2*std::cos(w)/(1+alpha);a2=1-2*b0;
        lo=1-std::exp(-2*pi*320/rate);
        hi=1-std::exp(-2*pi*5400/rate);
        slew=1-std::exp(-1./(.035*rate));
        for(int ch=0;ch<2;++ch){
            auto& p=path[ch];
            const double radius=layout.earDistance(ch);
            const double angle=std::clamp(layout.angle(ch),0.,pi/2);
            const double arc=azimuth*pi/180-angle;
            // Chord from the real speaker to a virtual source at equal radius.
            // Use excess travel only for a quiet reflection, never the direct path.
            const double chord=2*radius*std::sin(.5*arc);
            p.targetDelay=rate*std::clamp(.004+chord/34300.,.004,.018);
            p.targetWidth=std::clamp(.22*arc,.03,.38);
        }
    }
    void add(double left,double right,double& l,double& r,DirectionalEq* shape=nullptr){
        for(int ch=0;ch<2;++ch){
            auto& p=path[ch];
            p.width+=slew*(p.targetWidth-p.width);
            p.delay+=slew*(p.targetDelay-p.delay);
            const double x=ch?right:left;
            const double presence=b0*x+p.z1;
            p.z1=p.z2-a1*presence;p.z2=-b0*x-a2*presence;
            const double direct=x-(.04+.34*depth)*presence;
            p.slow+=lo*(direct-p.slow);p.fast+=hi*(direct-p.fast);
            const double band=p.fast-p.slow;
            p.ring[pos]=float(band);
            const int n=int(p.delay),i=(pos+Path::size-n)%Path::size;
            const double echo=p.ring[i]+(p.delay-n)*(p.ring[(i+Path::size-1)%Path::size]-p.ring[i]);
            // Equal and opposite residual keeps the folded mono sum stable.
            const double residual=p.width*(.45*band+(.35+.32*depth)*echo);
            if(shape){
                (ch?r:l)+=shape->apply(ch,0,direct+residual);
                (ch?l:r)-=shape->apply(ch,1,residual);
            }else{
                (ch?r:l)+=direct+residual;
                (ch?l:r)-=residual;
            }
        }
        pos=(pos+1)%Path::size;
    }
};
