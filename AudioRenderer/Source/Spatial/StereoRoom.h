#pragma once
#include "../Calibration/SpeakerLayout.h"
#include "EarKernels.h"
#include "RearEnvironment.h"

// Parallel room send for ordinary two-channel material. The direct stereo
// renderer owns the centre image, bass and user-selected separation.
class StereoRoom {
    struct Split {
        double low[3]{};
        void bands(double x,const double* pole,double* out){
            for(int i=0;i<3;++i){
                low[i]+=pole[i]*(x-low[i]);
                if(std::abs(low[i])<1e-24)low[i]=0;
            }
            out[0]=low[1]-low[0];
            out[1]=low[2]-low[1];
            out[2]=x-low[2];
        }
    } left,right;
    struct Band {
        double ll=0,rr=0,lr=0,fast=0,send=0;
        double weight(double l,double r,double avg,double attack,double smooth){
            ll+=avg*(l*l-ll);rr+=avg*(r*r-rr);lr+=avg*(l*r-lr);
            fast+=attack*(l*l+r*r-fast);
            if(ll+rr+fast<1e-24){*this={};return 0;}
            // Normalized covariance determinant suppresses coherent sources
            // (including panned vocals) and hard-panned isolated transients.
            const double energy=ll+rr+1e-10;
            const double diffuse=std::clamp(4*(ll*rr-lr*lr)/(energy*energy),0.,1.);
            const double onset=std::min(1.,1.4*energy/(fast+1e-10));
            send+=smooth*(diffuse*onset-send);
            return send;
        }
    } band[3];
    static constexpr int capacity=560; // ceil(128 * 192000 / 44100)
    float sum[2*capacity]{},diff[2*capacity]{};
    float coeff[2][2][capacity]{};
    int pos=0,n=0;
    double pole[3]{},avg=0,attack=0,smooth=0,ramp=0;
    double mix[3]{};
    friend struct AudioStatusProbe;
    DWORD target=0;
    bool ready=false;
    RearEnvironment room;
    void prepare(double rate,const SpeakerLayout& layout){
        constexpr double pi=3.141592653589793;
        const double slot=std::clamp(((layout.angle(0)+layout.angle(1))*90./pi-10.)/5.,0.,14.);
        const int base=std::min(13,int(slot));
        const float w=float(slot-base);
        const double step=44100./rate;
        n=int(std::ceil(128/step));
        for(int path=0;path<2;++path)for(int b=0;b<2;++b){
            const int index=path*2; // 90 and 145 degrees
            for(int i=0;i<n;++i){
                const float a=EarKernels::resample(EarKernels::earBank[base][index][b],i*step,step);
                const float c=EarKernels::resample(EarKernels::earBank[base+1][index][b],i*step,step);
                coeff[path][b][i]=a+w*(c-a);
            }
        }
        const double hz[]={200,950,4200};
        for(int i=0;i<3;++i)pole[i]=1-std::exp(-2*pi*hz[i]/rate);
        avg=1-std::exp(-1./(.055*rate));
        attack=1-std::exp(-1./(.004*rate));
        smooth=1-std::exp(-1./(.018*rate));
        ramp=1./(.035*rate);
        room.tune(rate,.5*(layout.earDistance(0)+layout.earDistance(1)));
        ready=true;
    }
public:
    void reset(){
        if(!ready)return;
        left={};right={};
        for(auto& b:band)b={};
        pos=0;
        std::fill_n(sum,2*capacity,0.f);
        std::fill_n(diff,2*capacity,0.f);
        room.reset();
    }
    void invalidate(){
        ready=false;target=0;
        std::fill_n(mix,3,0.);
    }
    void select(DWORD mode,double rate,const SpeakerLayout& layout){
        target=mode;
        if(target && !ready){prepare(rate,layout);reset();}
    }
    void add(double x,double y,double& l,double& r){
        if(!ready || (!target && mix[0]+mix[1]+mix[2]==0))return;
        double total=0;
        for(DWORD i=0;i<3;++i){
            mix[i]=std::clamp(target==i+1?1.:0.,mix[i]-ramp,mix[i]+ramp);
            total+=mix[i];
        }
        if(total==0){reset();return;}
        // Crossfade without a gain bump if a second selection interrupts a fade.
        const double norm=1./std::max(1.,total);
        double a[3],b[3],m=0,s=0;
        left.bands(x,pole,a);right.bands(y,pole,b);
        for(int i=0;i<3;++i){
            const double d=.5*(a[i]-b[i]),c=.5*(a[i]+b[i]);
            const double w=band[i].weight(a[i],b[i],avg,attack,smooth);
            const double width=std::clamp((band[i].ll+band[i].rr-2*band[i].lr)/(band[i].ll+band[i].rr+1e-10),0.,1.);
            // No centre send from identical L/R. Keep the vocal band conservative.
            const double g=i==1?.68:1.;
            m+=g*c*width*(.28*mix[1]+.48*mix[2]*w);
            s+=g*d*(mix[0]+.74*mix[1]+mix[2]*(.15+.9*w));
        }
        if(--pos<0)pos=n-1;
        sum[pos]=sum[pos+n]=float(m*norm);
        diff[pos]=diff[pos+n]=float(s*norm);
        double outL[2]{},outR[2]{};
        for(int path=0;path<2;++path){
            float u=0,v=0;
            for(int i=0;i<n;++i){
                u+=sum[pos+i]*coeff[path][0][i];
                v+=diff[pos+i]*coeff[path][1][i];
            }
            outL[path]=u+v;outR[path]=u-v;
        }
        double al=0,ar=0;
        room.reflections(outL[1],outR[1],outL[0],outR[0],al,ar);
        const double side=(.20*mix[1]+.15*mix[2])*norm;
        const double rear=(.12*mix[1]+.19*mix[2])*norm;
        const double wet=(.62*mix[0]+.72*mix[1]+.84*mix[2])*norm;
        l+=wet*al+side*outL[0]+rear*outL[1];
        r+=wet*ar+side*outR[0]+rear*outR[1];
    }
};
