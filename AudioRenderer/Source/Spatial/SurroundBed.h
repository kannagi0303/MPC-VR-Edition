#pragma once
#include "StereoSpeaker.h"
#include "SpatialDownmix.h"
#include "RearPhase.h"
#include "RearContrast.h"
#include "BedAlignment.h"
#include "RearEnvironment.h"

// Keep the upstream PCM contract separate from the native renderer's contract.
struct SurroundFormat {
    WAVEFORMATEXTENSIBLE stereo{};
    AM_MEDIA_TYPE out{};
    DWORD mask=0;
    int channels=0;
    explicit SurroundFormat(const AM_MEDIA_TYPE& t):out(t){
        if(t.majortype!=MEDIATYPE_Audio || t.formattype!=FORMAT_WaveFormatEx ||
           !t.pbFormat || t.cbFormat<sizeof(WAVEFORMATEX))return;
        auto w=*reinterpret_cast<const WAVEFORMATEX*>(t.pbFormat);
        int n=w.nChannels;
        if(n<3 || n>8 || w.nSamplesPerSec<32000 || w.nSamplesPerSec>192000 ||
           (w.wBitsPerSample!=16 && w.wBitsPerSample!=24 && w.wBitsPerSample!=32) ||
           w.nBlockAlign!=n*w.wBitsPerSample/8)return;
        DWORD m=0;
        if(w.wFormatTag==WAVE_FORMAT_EXTENSIBLE){
            if(t.cbFormat<sizeof(stereo)||w.cbSize<22)return;
            stereo=*reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(t.pbFormat);
            if(stereo.SubFormat!=t.subtype)return;
            m=stereo.dwChannelMask;
            auto bits=stereo.Samples.wValidBitsPerSample;
            if(bits && (bits<16 || bits>w.wBitsPerSample))return;
            stereo.dwChannelMask=3;
            w.cbSize=22;
        }else if(w.wFormatTag!=(t.subtype==MEDIASUBTYPE_PCM?WAVE_FORMAT_PCM:WAVE_FORMAT_IEEE_FLOAT))return;
        else w.cbSize=0;
        if(t.subtype!=MEDIASUBTYPE_PCM && (t.subtype!=MEDIASUBTYPE_IEEE_FLOAT || w.wBitsPerSample!=32))return;
        if(!m){
            constexpr DWORD defaults[]={0,0,0,7,0x33,0x37,0x3f,0,0x63f};
            m=defaults[n];
        }
        if((m&3)!=3 || (m&~0x63fu) || ((m&0x30)!=0 && (m&0x30)!=0x30) ||
           ((m&0x600)!=0 && (m&0x600)!=0x600))return;
        int count=0;
        for(auto bits=m;bits;bits&=bits-1)++count;
        if(count!=n)return;
        mask=m;
        channels=n;
        w.nChannels=2;
        w.nBlockAlign=w.wBitsPerSample/4;
        w.nAvgBytesPerSec=w.nSamplesPerSec*w.nBlockAlign;
        stereo.Format=w;
        out.lSampleSize=w.nBlockAlign;
        out.cbFormat=sizeof(w)+w.cbSize;
        out.pbFormat=reinterpret_cast<BYTE*>(&stereo);
    }
};

class SurroundBed {
    #include "SurroundKemar.inc"
    #include "RearRelative.inc"
    #include "VirtualSpeaker.inc"
    #include "Transaural.inc"
    #include "Cancellation.inc"

    struct Stereo { double l=0,r=0; };
    // Symmetric 2x2 ear matrix diagonalized into sum and difference FIRs.
    struct Pair {
        static constexpr int capacity=560;
        float mid[capacity*2]{},side[capacity*2]{},sum[capacity]{},diff[capacity]{};
        float altSum[capacity]{},altDiff[capacity]{};
        float physicalSum[capacity]{},physicalDiff[capacity]{};
        float matrixSum[capacity]{},matrixDiff[capacity]{};
        float cross[capacity]{},earSum[capacity]{},earDiff[capacity]{};
        int cursor=0,len=0;
        void reset(){
            cursor=0;
            std::fill_n(mid,capacity*2,0.f);
            std::fill_n(side,capacity*2,0.f);
        }
        void setMatrix(int index,double rate,double angle){
            const double slot=std::clamp((angle-10.)/5.,0.,14.);
            const int base=std::min(13,int(slot));
            const float weight=float(slot-base);
            const double step=44100./rate;
            if(index>0){
                float correction[128];
                for(int j=0;j<128;++j){
                    const float a=crossBank[base][index-1][j];
                    correction[j]=a+weight*(crossBank[base+1][index-1][j]-a);
                }
                for(int j=0;j<len;++j)cross[j]=EarKernels::resample(correction,j*step,step);
            }
            for(int band=0;band<2;++band){
                float taps[128];
                for(int j=0;j<128;++j){
                    const float a=matrixBank[base][index][band][j];
                    taps[j]=a+weight*(matrixBank[base+1][index][band][j]-a);
                }
                auto ear=band?earDiff:earSum;
                for(int j=0;j<len;++j){
                    const float a=EarKernels::resample(EarKernels::earBank[base][index][band],j*step,step);
                    const float b=EarKernels::resample(EarKernels::earBank[base+1][index][band],j*step,step);
                    ear[j]=a+weight*(b-a);
                }
                auto dest=band?matrixDiff:matrixSum;
                for(int j=0;j<len;++j)dest[j]=EarKernels::resample(taps,j*step,step);
            }
        }
        void set(int index,double rate){
            reset();
            const double step=44100./rate;
            len=int(std::ceil(128/step));
            for(int i=0;i<len;++i){
                const double x=i*step;
                const int k=int(x);
                auto tap=[&](const float* h){
                    return float(step*((1-(x-k))*h[k]+(x-k)*(k<127?h[k+1]:0.f)));
                };
                float nearTap=tap(hrir[index][0]),farTap=tap(hrir[index][1]);
                sum[i]=nearTap+farTap;
                diff[i]=nearTap-farTap;
                const float pn=EarKernels::resample(physical[index][0],x,step);
                const float pf=EarKernels::resample(physical[index][1],x,step);
                physicalSum[i]=pn+pf;
                physicalDiff[i]=pn-pf;
                if(index>0){
                    const float a=tap(relative[index-1][0]),b=tap(relative[index-1][1]);
                    altSum[i]=a+b;
                    altDiff[i]=a-b;
                }
            }
        }
        Stereo earTarget() const {return project(*this);}
        Stereo project(const Pair& bank) const {
            float m=0,s=0;
            for(int i=0;i<len;++i){
                m+=mid[cursor+i]*bank.earSum[i];
                s+=side[cursor+i]*bank.earDiff[i];
            }
            return {m+s,m-s};
        }
        Stereo rearMatrix(double cancel) const {
            float m=0,s=0;
            for(int i=0;i<len;++i){
                m+=mid[cursor+i]*matrixSum[i];
                s+=side[cursor+i]*matrixDiff[i];
            }
            if(cancel>0){
                // A single opposite-speaker correction, sharing the input history
                // and 48-sample matrix alignment. Do not cancel target far-ear sound.
                float u=0,v=0;
                for(int i=0;i<len;++i){
                    u+=mid[cursor+i]*cross[i];
                    v+=side[cursor+i]*cross[i];
                }
                return {m+s+cancel*(u-v),m-s+cancel*(u+v)};
            }
            return {m+s,m-s};
        }
        void add(double a,double b,Stereo& legacy,Stereo& matrix,
                 double blend,double physicalMix,double matrixMix,bool historyOnly){
            if(--cursor<0)cursor=len-1;
            mid[cursor]=mid[cursor+len]=float(.5*(a+b));
            side[cursor]=side[cursor+len]=float(.5*(a-b));
            if(historyOnly)return;
            // Shared history allows a change without restarting the FIR.
            auto dot=[&](const float* h,const float* samples){
                float value=0;
                for(int i=0;i<len;++i)value+=samples[cursor+i]*h[i];
                return value;
            };
            if(matrixMix>0){
                const float u=dot(matrixSum,mid),v=dot(matrixDiff,side);
                matrix.l+=u+v;
                matrix.r+=u-v;
                if(matrixMix>=1)return;
            }
            float m=0,s=0;
            if(physicalMix<1){
                const bool useAlt=blend>=1;
                m=dot(useAlt?altSum:sum,mid);
                s=dot(useAlt?altDiff:diff,side);
                if(blend>0 && !useAlt){
                    m+=float(blend)*(dot(altSum,mid)-m);
                    s+=float(blend)*(dot(altDiff,side)-s);
                }
            }
            if(physicalMix>0){
                m+=float(physicalMix)*(dot(physicalSum,mid)-m);
                s+=float(physicalMix)*(dot(physicalDiff,side)-s);
            }
            legacy.l+=m+s;
            legacy.r+=m-s;
        }
    } back,side;
    SpatialDownmix rearEncoder,sideEncoder;
    SpatialDownmix anchorSide,shapedRear;
    DirectionalEq directionalEq,humanEq;
    SpatialDownmix humanRear;
    BedAlignment frontDelay,sideDelay;
    double bypass=0,bypassTarget=0,earSide=0,sideTarget=0,earRear=0,earTarget=0;
    RearEnvironment environment;
    RearContrast contrast;
    double contrastMix=0,contrastTarget=0;
    double cancelMix=0,cancelTarget=0;
    double humanMix=0,humanTarget=0;
    RearPhase phaseFilter;
    double phaseMix=0,phaseTarget=0;
    double directional=0,directionalTarget=0;
    void resetDirectional(){
        humanRear.reset();humanEq.reset();
        phaseFilter.reset();anchorSide.reset();shapedRear.reset();directionalEq.reset();
    }
    double fold=0,foldTarget=0,spatial=0,spatialTarget=0;
    BinauralXtc xtc;
    OffAxisEq eq;
    double low=0,low2=0,alpha=0;
    double matrixMix=0,matrixTarget=0;
    double physicalMix=0,physicalTarget=0;
    double rearMix=0,rearTarget=0,rearStep=0;
    DWORD mask=0;
public:
    bool hasLfe() const {return (mask&8)!=0;}
    bool changingDownmix() const {
        return bypass!=bypassTarget || spatial!=spatialTarget || fold!=foldTarget;
    }
    void selectMode(DWORD mode){
        if(mode==17)mode=5; // Plain fold, spatial bypass handled by StereoSpeaker.
        // I variants extend H2 only for discrete side + back pairs.
        environment.select(mode);
        bypassTarget=mode>=12 && mode<=16?1.:0.;
        sideTarget=mode>=12 && mode<=16?1.:0.;
        earTarget=mode>=13 && mode<=16?1.:0.;
        contrastTarget=mode==11?1.:0.;
        foldTarget=mode>=5 && mode<=16 ? 1. : 0.;
        if(foldTarget){
            spatialTarget=mode>=6?1.:0.;
            directionalTarget=mode>=7?1.:0.;
            phaseTarget=mode>=8?1.:0.;
            humanTarget=mode>=9?1.:0.;
            cancelTarget=mode>=10?1.:0.;
            return;
        }
        matrixTarget=mode>=3?1.:0.;
        if(mode>=3)return;
        physicalTarget=mode==2?1.:0.;
        if(mode!=2)rearTarget=mode==1?1.:0.;
    }
    int channels=0;
    void reset(){
        environment.reset();
        bypass=bypassTarget;earSide=sideTarget;earRear=earTarget;
        frontDelay.reset();sideDelay.reset();
        contrastMix=contrastTarget;contrast.reset();
        cancelMix=cancelTarget;
        humanMix=humanTarget;
        phaseMix=phaseTarget;
        directional=directionalTarget;resetDirectional();
        fold=foldTarget;spatial=spatialTarget;
        rearEncoder.reset();sideEncoder.reset();
        matrixMix=matrixTarget;
        rearMix=rearTarget;
        physicalMix=physicalTarget;
        low=low2=0;
        back.reset();side.reset();xtc.reset();eq.reset();
    }
    void tune(double rate,const SpeakerLayout& layout){
        if(!channels)return;
        // The symmetric inverse uses the mean horizontal half-angle.
        const double angle=(layout.angle(0)+layout.angle(1))*90./3.141592653589793;
        const bool both=(mask&0x630)==0x630;
        if(both)environment.tune(rate,.5*(layout.earDistance(0)+layout.earDistance(1)));
        if(mask&0x30)back.setMatrix(both?2:1,rate,angle);
        if(mask&0x600)side.setMatrix(both?0:1,rate,angle);
        rearEncoder.configure(rate,layout,both?145.:110.);
        sideEncoder.configure(rate,layout,90.);
        // Listening reference: B rear was perceived as lateral.
        anchorSide.configure(rate,layout,145.);
        shapedRear.configure(rate,layout,both?145.:110.);
        directionalEq.configure(rate,both);
        humanRear.configure(rate,layout,both?145.:110.);
        humanEq.configure(rate,both,true);
        xtc.configure(rate,layout);
        eq.configure(rate,layout);
    }
    void configure(const SurroundFormat& fmt,const SpeakerLayout& layout,DWORD mode){
        channels=fmt.channels;
        mask=fmt.mask;
        if(!channels)return;
        double rate=fmt.stereo.Format.nSamplesPerSec;
        frontDelay.configure(rate);sideDelay.configure(rate);
        contrast.configure(rate);
        phaseFilter.configure(rate);
        selectMode(mode);
        rearStep=1./(.030*rate);
        bool both=(mask&0x630)==0x630;
        back.set(both?2:1,rate);
        side.set(both?0:1,rate);
        alpha=1-std::exp(-6.283185307179586*120/rate);
        tune(rate,layout);
        reset();
    }
    void process(StereoSpeaker& dsp,const BYTE* src,BYTE* dst,long frames){
        // Fixed summing headroom, no time-varying gain. Surround ear signals
        // bypass stereo widening and get their own geometry-dependent XTC.
        const double gain=channels>6?.32:.4;
        for(long i=0;i<frames;++i){
            auto next=[&](){
                double x=dsp.read(src);src+=dsp.bytes;
                return std::isfinite(x)?std::clamp(x,-1.,1.):0.;
            };
            double l=next(),r=next();
            const Stereo front{l,r};
            Stereo rearFeed,sideFeed;
            const double c=(mask&4)?next()*.70710678:0.;
            low+=alpha*(((mask&8)?next():0.)-low);
            low2+=alpha*(low-low2);
            l+=c+.5*low2;r+=c+.5*low2;
            Stereo legacy,matrix,isolated;
            auto ramp=[&](double& value,double target){
                value=std::clamp(target,value-rearStep,value+rearStep);
            };
            if(earSide==0 && sideTarget>0)sideDelay.reset();
            ramp(bypass,bypassTarget);ramp(earSide,sideTarget);ramp(earRear,earTarget);
            const bool dual=(mask&0x630)==0x630;
            if(dual && !earRear && !earTarget && environment.active())environment.reset();
            if(fold!=foldTarget){
                fold=std::clamp(foldTarget,fold-rearStep,fold+rearStep);
                if(!fold){rearEncoder.reset();sideEncoder.reset();resetDirectional();}
            }
            if(contrastMix!=contrastTarget){
                contrastMix=std::clamp(contrastTarget,contrastMix-rearStep,contrastMix+rearStep);
                if(!contrastMix)contrast.reset();
            }
            if(cancelMix!=cancelTarget)
                cancelMix=std::clamp(cancelTarget,cancelMix-rearStep,cancelMix+rearStep);
            if(humanMix!=humanTarget){
                humanMix=std::clamp(humanTarget,humanMix-rearStep,humanMix+rearStep);
                if(!humanMix){humanRear.reset();humanEq.reset();}
                if(humanMix==1){shapedRear.reset();directionalEq.reset();}
            }
            if(phaseMix!=phaseTarget){
                phaseMix=std::clamp(phaseTarget,phaseMix-rearStep,phaseMix+rearStep);
                if(!phaseMix)phaseFilter.reset();
            }
            if(directional!=directionalTarget){
                directional=std::clamp(directionalTarget,directional-rearStep,directional+rearStep);
                if(!directional)resetDirectional();
            }
            if(spatial!=spatialTarget)
                spatial=std::clamp(spatialTarget,spatial-rearStep,spatial+rearStep);
            if(matrixMix!=matrixTarget)
                matrixMix=std::clamp(matrixTarget,matrixMix-rearStep,matrixMix+rearStep);
            if(physicalMix!=physicalTarget)
                physicalMix=std::clamp(physicalTarget,physicalMix-rearStep,physicalMix+rearStep);
            if(rearMix!=rearTarget)
                rearMix=std::clamp(rearTarget,rearMix-rearStep,rearMix+rearStep);
            auto pair=[&](Pair& p,double mix,Stereo& feed){
                double a=next();
                double b=next();
                // Apply before both the matrix history and the spectral branch.
                // A sole 5.1 SL/SR pair maps to rearFeed as well.
                if(contrastMix>0 && &feed==&rearFeed)contrast.apply(a,b,contrastMix);
                feed={a,b};
                p.add(a,b,legacy,matrix,mix,physicalMix,matrixMix,fold>=1);
            };
            if(mask&0x30)pair(back,rearMix,rearFeed);
            // Some decoders label a sole 5.1 surround pair as SL/SR.
            if(mask&0x600)pair(side,(mask&0x30)?0.:rearMix,(mask&0x30)?sideFeed:rearFeed);
            // The matrix already cancels crosstalk. Crossfade speaker feeds
            // before the shared cabinet EQ, never feed the inverse into XTC.
            xtc.apply(legacy.l,legacy.r);
            double sl=legacy.l+matrixMix*(matrix.l-legacy.l);
            double sr=legacy.r+matrixMix*(matrix.r-legacy.r);
            sl+=eq.delta(sl,0);sr+=eq.delta(sr,1);
            // A and B share center, LFE, headroom and the ordinary stereo
            // renderer. Keep both encoders warm during A/B comparisons.
            if(fold>0){
                const Stereo plain{rearFeed.l+sideFeed.l,rearFeed.r+sideFeed.r};
                Stereo encoded;
                if(mask&0x630)rearEncoder.add(rearFeed.l,rearFeed.r,encoded.l,encoded.r);
                if((mask&0x630)==0x630)sideEncoder.add(sideFeed.l,sideFeed.r,encoded.l,encoded.r);
                if(directional>0){
                    Stereo shaped;
                    // E2 changes only the surround spectral profile ahead of D's crossover.
                    if(mask&0x630){
                        if(humanMix<1)shapedRear.add(rearFeed.l,rearFeed.r,shaped.l,shaped.r,&directionalEq);
                        if(humanMix>0){
                            Stereo human;
                            humanRear.add(rearFeed.l,rearFeed.r,human.l,human.r,&humanEq);
                            shaped.l+=humanMix*(human.l-shaped.l);
                            shaped.r+=humanMix*(human.r-shaped.r);
                        }
                    }
                    if(phaseMix>0 && (mask&0x630)){
                        // Use only the rear pair here. Add the unchanged C side afterwards.
                        const auto m=((mask&0x30)?back:side).rearMatrix(cancelMix);
                        phaseFilter.mix(shaped.l,shaped.r,m.l,m.r,phaseMix);
                    }

                    if(earRear>0 && (mask&0x630)){
                        auto h=((mask&0x30)?back:side).earTarget();
                        if(dual && environment.active()){
                            const auto lateral=environment.reflects()?back.project(side):Stereo{};
                            environment.apply(h.l,h.r,lateral.l,lateral.r,rearStep);
                        }
                        shaped.l+=earRear*(h.l-shaped.l);
                        shaped.r+=earRear*(h.r-shaped.r);
                    }
                    if(dual){
                        if(earSide==0)anchorSide.add(sideFeed.l,sideFeed.r,shaped.l,shaped.r);
                        else{
                            Stereo anchor;
                            anchorSide.add(sideFeed.l,sideFeed.r,anchor.l,anchor.r);
                            auto h=side.earTarget();
                            sideDelay.alignSide(h.l,h.r,1-earRear/earSide);
                            shaped.l+=anchor.l+earSide*(h.l-anchor.l);
                            shaped.r+=anchor.r+earSide*(h.r-anchor.r);
                        }
                    }
                    encoded.l+=directional*(shaped.l-encoded.l);
                    encoded.r+=directional*(shaped.r-encoded.r);
                }
                const double a=fold*.70710678*(plain.l+spatial*(encoded.l-plain.l));
                const double b=fold*.70710678*(plain.r+spatial*(encoded.r-plain.r));
                isolated={a*bypass,b*bypass};
                l+=a-isolated.l;r+=b-isolated.r;
                sl*=1-fold;sr*=1-fold;
            }
            l*=gain;r*=gain;
            const double bass=dsp.effects.process(l,r);
            dsp.render(l,r);
            dsp.field.add(l,r,front.l,front.r,rearFeed.l,rearFeed.r,sideFeed.l,sideFeed.r,gain,true);
            if(mask&0x630){
                double a=l+bass,b=r+bass;
                frontDelay.process(a,b,earSide,earSide-earRear);
                if(earSide>0){l=a-bass;r=b-bass;}
            }
            l+=gain*isolated.l;r+=gain*isolated.r;
            dsp.write(dst,std::clamp(l+bass+gain*sl,-1.,1.));
            dsp.write(dst+dsp.bytes,std::clamp(r+bass+gain*sr,-1.,1.));
            dst+=2*dsp.bytes;
        }
    }
};
