#pragma once
#include <algorithm>
#include <cmath>

// First-order virtual walls. Inputs are already rendered speaker feeds,
// never run the reflected paths through a second crosstalk inverse.
class RearEnvironment {
    struct Frame { float l,r; };
    struct Wall {
        static constexpr int size=4096;
        Frame history[size]{};
        int pos=0,delay=1;
        double lateral=0,gain=0,k=0;
        double l=0,r=0;
        bool flip=false;
        void configure(double rate,double radius,double x,double y,double absorption,bool opposite){
            const double length=std::hypot(x,y);
            delay=std::clamp(int(std::round(rate*(length-radius)/343.)),1,size-1);
            gain=absorption*radius/length;
            // Approximate the image angle using the existing 90 and 145 degree banks.
            lateral=std::clamp((std::atan2(x,y)*57.295779513-35.)/55.,0.,1.);
            flip=opposite;
            k=1-std::exp(-6.28318530718*4300./rate);
        }
        void add(double a,double b,double x,double y,double& outL,double& outR){
            l+=k*(a+lateral*(x-a)-l);
            r+=k*(b+lateral*(y-b)-r);
            if(std::abs(l)<1e-24)l=0;
            if(std::abs(r)<1e-24)r=0;
            const auto v=history[pos];
            history[pos]={float(l),float(r)};
            if(++pos==delay)pos=0;
            outL+=gain*(flip?v.r:v.l);
            outR+=gain*(flip?v.l:v.r);
        }
        void reset(){pos=0;l=r=0;std::fill_n(history,size,Frame{});}
    } wall[3];
    struct Allpass {
        double buf[2048]{};
        int pos=0,n=1;
        double step(double x,double g){
            const double y=buf[pos]-g*x;
            const double state=x+g*y;
            buf[pos]=std::abs(state)<1e-24?0:state;
            if(++pos==n)pos=0;
            return y;
        }
        void reset(){pos=0;std::fill_n(buf,2048,0.);}
    } ap[2];
    double early=0,diffuse=0,eTarget=0,dTarget=0,low=0,k=0;
    void clear(){
        for(auto& w:wall)w.reset();
        for(auto& a:ap)a.reset();
        low=0;
    }
public:
    void select(DWORD mode){
        eTarget=(mode==14 || mode==16)?1.:0.;
        dTarget=(mode==15 || mode==16)?1.:0.;
    }
    void reset(){clear();early=eTarget;diffuse=dTarget;}
    void tune(double rate,double cm){
        const double radius=std::clamp(cm*.01,.45,2.2);
        const double x=radius*.573576436,y=radius*.819152044;
        const double halfWidth=x+1.35,back=y+1.05;
        wall[0].configure(rate,radius,x,2*back-y,.54,false);
        wall[1].configure(rate,radius,2*halfWidth-x,y,.63,false);
        wall[2].configure(rate,radius,2*halfWidth+x,y,.46,true);
        ap[0].n=int(std::round(rate*.0047));
        ap[1].n=int(std::round(rate*.0073));
        k=1-std::exp(-6.28318530718*260./rate);
        clear();
    }
    void reflections(double l,double r,double sideL,double sideR,double& a,double& b){
        for(auto& w:wall)w.add(l,r,sideL,sideR,a,b);
    }
    bool active()const{return early || diffuse || eTarget || dTarget;}
    bool reflects()const{return early || eTarget;}
    void apply(double& l,double& r,double sideL,double sideR,double step){
        const bool wasEarly=early>0;
        early=std::clamp(eTarget,early-step,early+step);
        diffuse=std::clamp(dTarget,diffuse-step,diffuse+step);
        if(!active()){clear();return;}
        double a=0,b=0;
        if(early){
            reflections(l,r,sideL,sideR,a,b);
        }else if(wasEarly){
            for(auto& w:wall)w.reset();
        }
        // Opposite all-pass gains cancel the instantaneous term in the sum.
        // Only the delayed common signal widens; preserve the original difference.
        const double mid=.5*(l+r);
        low+=k*(mid-low);
        if(std::abs(low)<1e-24)low=0;
        const double spread=.34*diffuse*(ap[0].step(mid-low,.56)+ap[1].step(mid-low,-.56));
        const double trim=1-.035*early-.045*diffuse;
        l=trim*(l+early*a+spread);
        r=trim*(r+early*b-spread);
    }
};
