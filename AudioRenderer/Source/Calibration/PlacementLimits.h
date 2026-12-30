#pragma once
#include "SpeakerLayout.h"
#include <array>
#include <cwchar>

// UI only. CC and the native calibration page measure the same three sides
// in cm. Only the suggested repairs are rounded, in the selected unit.
namespace PlacementLimits {
    enum Side { Spacing, Left, Right, Ear };
    using Measurements=std::array<double,4>;
    struct Labels { wchar_t text[3][32]{}; };
    struct Span {
        double lo=1,hi=0;
        bool valid() const {return lo<=hi;}
        Span intersect(Span b) const {return {std::max(lo,b.lo),std::min(hi,b.hi)};}
        // The maximum forward distance can exclude the middle of a range.
        // Suggest only the closest continuous interval, never across a gap.
        Span nearest(Span gap,double current) const {
            if(!gap.valid())return *this;
            const Span a{lo,std::min(hi,gap.lo)}, b{std::max(lo,gap.hi),hi};
            if(!a.valid())return b;
            if(!b.valid())return a;
            return current-a.hi<=b.lo-current?a:b;
        }
    };
    using Bounds=std::array<Span,3>;
    constexpr Bounds nativeBounds{{{1,5500},{0.1,10000},{0.1,10000}}};

    inline Span feasible(const Measurements& v,int side,bool linked,Span limits){
        const double a=v[Spacing],l=v[Left],r=v[Right],z=v[Ear];
        // Project the fixed ear distances onto the speaker axis at the two
        // forward-depth boundaries in SpeakerLayout::setTriangle.
        const auto boundary=[&](double depth)->Span{
            const double h2=z*z+depth*depth;
            if(side==Spacing){
                if(l*l<h2 || r*r<h2)return {};
                const double x=std::sqrt(l*l-h2),y=std::sqrt(r*r-h2);
                return {std::abs(x-y),x+y};
            }
            const double fixed=side==Left?r:l;
            if(fixed*fixed<h2)return {};
            const double x=std::sqrt(fixed*fixed-h2);
            return {std::sqrt((a-x)*(a-x)+h2),std::sqrt((a+x)*(a+x)+h2)};
        };
        if(linked && side==Left){
            const double base=a*a/4+z*z;
            return limits.intersect({std::sqrt(base+1),std::sqrt(base+4999.*4999.)});
        }
        // abs(seat offset) <= 5000 cm.
        if(side==Spacing)limits.lo=std::max(limits.lo,std::abs((l-r)*(l+r))/10000.);
        else {
            const double fixed=side==Left?r*r:l*l;
            limits=limits.intersect({std::sqrt(std::max(0.,fixed-10000*a)),std::sqrt(fixed+10000*a)});
        }
        const auto outer=boundary(1);
        if(!outer.valid())return {};
        return limits.intersect(outer).nearest(boundary(4999),v[side]);
    }

    inline Labels suggest(const SpeakerLayout& original,Measurements v,bool linked,int edited,
                          const Bounds& ranges=nativeBounds,double unit=1.){
        Labels result{};
        if(linked)v[Right]=v[Left];
        for(double x:v)if(!std::isfinite(x))return result;
        if(!(unit>0 && std::isfinite(unit)) || std::abs(v[Ear])>500)return result;
        const auto accepts=[&](const Measurements& t){
            auto p=original;
            return p.setTriangle(t[Spacing],t[Left],t[Right],t[Ear]) && p.valid();
        };
        if(accepts(v))return result;
        for(int side=Spacing;side<=Right;++side){
            if(side==edited || (linked && side==Right))continue;
            Span limits=ranges[side];
            if(linked && side==Left)limits=limits.intersect(ranges[Right]);
            // Another field outside the input domain cannot be fixed here.
            if(!(v[Spacing]>=1 && v[Spacing]<=5500) && side!=Spacing)continue;
            const Span span=feasible(v,side,linked,limits);
            if(!span.valid())continue;
            // Verify rounded endpoints against the actual layout. Use the
            // least precision that admits a value in a very narrow interval.
            for(double scale=1;scale<=10000;scale*=10){
                double lo=std::ceil(span.lo/unit*scale),hi=std::floor(span.hi/unit*scale);
                if(lo>hi)continue;
                const auto fits=[&](double n){
                    auto trial=v;
                    trial[side]=n/scale*unit;
                    if(linked && side==Left)trial[Right]=trial[Left];
                    return accepts(trial);
                };
                if(!fits(lo))++lo;
                if(!fits(hi))--hi;
                if(lo>hi || !fits(lo) || !fits(hi))continue;
                auto& out=result.text[side];
                if(lo==hi)swprintf_s(out,L"= %.10g",lo/scale);
                else if(!linked)swprintf_s(out,L"%.10g\uff5e%.10g",lo/scale,hi/scale);
                else if(v[side]<span.lo)swprintf_s(out,L"\u2265 %.10g",lo/scale);
                else swprintf_s(out,L"\u2264 %.10g",hi/scale);
                break;
            }
        }
        return result;
    }
}
