#pragma once
#include "SpeakerLayout.h"

// Relative off-axis power only. Diameter is a proxy, not a measured crossover.
class DriverResponse {
    struct Group {
        double diameter=0, split=0, factor[2]{};
        int copies=0;
    } groups[SpeakerLayout::capacity];
    int count=0;

    static double crossover(double large,double smaller){
        // Log interpolation through the original 24/11 and 11/4 cm estimates.
        const double p=std::log(8.)/std::log(6.);
        return std::clamp(500*std::pow(264/(large*smaller),p),100.,12000.);
    }
    static double power(double x){
        x=std::min(3.,x);
        double term=1, amplitude=1;
        for(int k=1;k<=12;++k){
            term*=-0.25*x*x/(k*(k+1));
            amplitude+=term;
        }
        return amplitude*amplitude;
    }
public:
    explicit DriverResponse(const SpeakerLayout& layout){
        double sorted[SpeakerLayout::capacity];
        std::copy_n(layout.diameter,layout.count,sorted);
        std::sort(sorted,sorted+layout.count);
        for(int i=static_cast<int>(layout.count)-1;i>=0;--i){
            if(!count || groups[count-1].diameter!=sorted[i])
                groups[count++].diameter=sorted[i];
            ++groups[count-1].copies;
        }
        for(int i=0;i<count;++i){
            auto& g=groups[i];
            if(i+1<count)g.split=crossover(g.diameter,groups[i+1].diameter);
            // Estimate vertical center from size, anchored to the reference cabinet.
            const double z=count==1?0:layout.height/66.*std::clamp(
                (11-g.diameter)*(g.diameter>11?21./13:12./7),-25.,25.);
            for(int ch=0;ch<2;++ch)
                g.factor[ch]=3.141592653589793*g.diameter*0.01*layout.sinOffAxis(ch,z)/343.;
        }
    }
    double relativeDb(double hz,int ch) const {
        double total=0,output=0,previous=0;
        for(int i=0;i<count;++i){
            const auto& g=groups[i];
            double cumulative=1;
            if(i+1<count){
                const double r=hz/g.split;
                cumulative=1/(1+r*r*r*r);
            }
            const double w=(cumulative-previous)*g.copies;
            total+=w;
            output+=w*power(hz*g.factor[ch]);
            previous=cumulative;
        }
        return 10*std::log10(output/total);
    }
};
