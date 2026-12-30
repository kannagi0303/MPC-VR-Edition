#pragma once
#include "../Calibration/OffAxisEq.h"
#include <array>

// Direct signals stay on their existing paths. Only early reflected energy
// enters the order-2 field. All channel pairs use the same world coordinates.
class HolographicField {
    #include "Soundfield.inc"
    static constexpr int capacity=560;
    static constexpr double pi=3.141592653589793;
    struct Pair { double l=0,r=0; };
    struct Band {
        double ll=0,rr=0,lr=0;
        double diffuse(Pair p,double alpha){
            ll+=alpha*(p.l*p.l-ll);
            rr+=alpha*(p.r*p.r-rr);
            lr+=alpha*(p.l*p.r-lr);
            const double power=ll+rr;
            if(power<1e-20){ll=rr=lr=0;return 0;}
            // Twice the smaller covariance eigenvalue / trace. Stereo proxy
            // for diffuseness, not a measured pressure/velocity vector.
            return std::clamp(1.-std::sqrt((ll-rr)*(ll-rr)+4*lr*lr)/power,0.,1.);
        }
    };
    struct Analysis {
        Pair poles[3]{};
        Band stats[3]{};
    } analysis[3];
    struct Ray {
        Pair line[8192]{};
        unsigned delay=0;
        double gain=0;
        // Positive y is left. Mirroring changes only the odd-y terms.
        void encode(unsigned pos,Pair p,double x,double y,double z,double* field){
            line[pos&8191]=p;
            auto q=line[(pos-delay)&8191];
            const double even=gain*(q.l+q.r),odd=gain*(q.l-q.r);
            const double norm=1./std::sqrt(x*x+y*y+z*z);
            x*=norm;y*=norm;z*=norm;
            constexpr double t=1.7320508075688772;
            field[0]+=even;field[1]+=odd*y;field[2]+=even*z;field[3]+=even*x;
            field[4]+=odd*t*x*y;field[5]+=odd*t*y*z;
            field[6]+=even*(1.5*z*z-.5);field[7]+=even*t*x*z;
            field[8]+=even*(.5*t)*(x*x-y*y);
        }
    } rays[3];
    struct Channel {
        float history[capacity*2]{},coeff[capacity]{};
    } sh[9];
    OffAxisEq eq;
    unsigned pos=0;
    int cursor=0,len=0;
    double split[3]{},tracking=0,step=0,mix=0,spread=0;
    bool enabled=false;
    void clear(){
        for(auto& a:analysis)a={};
        for(auto& r:rays)std::fill_n(r.line,8192,Pair{});
        for(auto& c:sh)std::fill_n(c.history,capacity*2,0.f);
        eq.reset();cursor=0;pos=0;spread=0;
    }
    Pair extract(int index,Pair p,double& energy,double& diffuse){
        auto& a=analysis[index];
        Pair wet{};
        for(int k=0;k<3;++k){
            auto& low=a.poles[k];
            low.l+=split[k]*(p.l-low.l);
            low.r+=split[k]*(p.r-low.r);
            if(std::abs(low.l)<1e-22)low.l=0;
            if(std::abs(low.r)<1e-22)low.r=0;
        }
        // Reject sub-bass. Keep a small deterministic return for isolated
        // surrounds, but never derive height from a centered stereo voice.
        for(int k=0;k<3;++k){
            Pair top=k==2?p:a.poles[k+1];
            Pair band{top.l-a.poles[k].l,top.r-a.poles[k].r};
            auto& b=a.stats[k];
            const double d=b.diffuse(band,tracking);
            const double w=(index==0?d:.36+.64*d)*(k==2?.72:1.);
            wet.l+=w*band.l; wet.r+=w*band.r;
            energy+=b.ll+b.rr; diffuse+=d*(b.ll+b.rr);
        }
        return wet;
    }
public:
    void select(bool on){enabled=on;}
    void reset(){clear();mix=enabled?1.:0.;}
    void configure(double rate,const SpeakerLayout& layout){
        const double angle=(layout.angle(0)+layout.angle(1))*90./pi;
        const double slot=std::clamp((angle-10.)/5.,0.,14.);
        const int base=std::min(13,int(slot));
        const double scale=44100./rate;
        len=int(std::ceil(128/scale));
        const double cutoff=std::min(1.,1./scale);
        for(int k=0;k<9;++k){
            auto& c=sh[k];
            for(int i=0;i<len;++i){
                const double x=i*scale;
                double value=0;
                for(int j=std::max(0,int(x)-11);j<=std::min(127,int(x)+12);++j){
                    const double t=pi*(x-j);
                    const double kernel=std::abs(t)<1e-9?cutoff:std::sin(t*cutoff)/t;
                    const double a=bank[base][k][j];
                    const double tap=a+(slot-base)*(bank[base+1][k][j]-a);
                    value+=tap*kernel*(.5+.5*std::cos(t/12));
                }
                c.coeff[i]=float(value*scale);
            }
        }
        constexpr double hz[]={170,900,4200},seconds[]={.0073,.0147,.0261},gain[]={.072,.108,-.075};
        for(int i=0;i<3;++i){
            split[i]=1-std::exp(-2*pi*hz[i]/rate);
            rays[i].delay=unsigned(std::lround(seconds[i]*rate));
            rays[i].gain=gain[i];
        }
        tracking=1-std::exp(-1/(.035*rate));
        step=1/(.030*rate);
        eq.configure(rate,layout);
        reset();
    }
    void add(double& l,double& r,double fl,double fr,double bl,double br,
             double sl,double sr,double gain,bool multichannel){
        if(!enabled && mix==0)return;
        mix=std::clamp(enabled?1.:0.,mix-step,mix+step);
        if(mix==0){clear();return;}
        double energy=0,diffuse=0;
        const Pair front=extract(0,{fl,fr},energy,diffuse);
        Pair rear{},side{};
        if(multichannel){
            rear=extract(1,{bl,br},energy,diffuse);
            side=extract(2,{sl,sr},energy,diffuse);
        }
        spread+=tracking*(diffuse/(energy+1e-15)-spread);
        double field[9]{};
        // A low front bounce, a high lateral return and a rear return.
        // Elevation varies continuously with the smoothed spatial estimate.
        rays[0].encode(pos,{front.l+.5*side.l,front.r+.5*side.r},.85,.6,-.35-.35*spread,field);
        rays[1].encode(pos,{front.l+side.l+rear.l,front.r+side.r+rear.r},-.2,.9,.48+.85*spread,field);
        rays[2].encode(pos,{front.r+rear.l+.6*side.l,front.l+rear.r+.6*side.r},-1.,.65,.1+.45*spread,field);
        ++pos;
        if(--cursor<0)cursor=len-1;
        double even=0,odd=0;
        for(int k=0;k<9;++k){
            auto& c=sh[k];
            c.history[cursor]=c.history[cursor+len]=float(field[k]);
            float v=0;
            for(int i=0;i<len;++i)v+=c.history[cursor+i]*c.coeff[i];
            if(k==1 || k==4 || k==5)odd+=v;else even+=v;
        }
        // Decoder already includes regularized loudspeaker inversion.
        const double a=even+odd,b=even-odd;
        l+=gain*mix*(a+eq.delta(a,0));
        r+=gain*mix*(b+eq.delta(b,1));
    }
};
