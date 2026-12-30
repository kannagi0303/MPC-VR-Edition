#pragma once
#include <algorithm>
#include <cmath>

// Keep the front sum coherent with the 48 / 44100 s ear-target bank.
// The F-derived rear in H1 carries another half crossover length.
class BedAlignment {
    static constexpr int capacity=320;
    struct Frame { double l,r; };
    Frame history[capacity]{};
    int cursor=0,delay=0,extra=0;
    double fraction=0;
public:
    void configure(double rate){
        const double samples=48.*rate/44100.;
        delay=int(samples);
        fraction=samples-delay;
        extra=int(std::ceil(18.*rate/44100.));
        reset();
    }
    void reset(){
        std::fill_n(history,capacity,Frame{});
        cursor=0;
    }
    void alignSide(double& l,double& r,double mix){
        history[cursor]={l,r};
        const auto x=history[(cursor+capacity-extra)%capacity];
        l+=mix*(x.l-l);r+=mix*(x.r-r);
        cursor=(cursor+1)%capacity;
    }
    void process(double& l,double& r,double amount,double longer){
        history[cursor]={l,r};
        auto read=[&](int n){
            const int j=(cursor+capacity-n)%capacity;
            const auto a=history[j],b=history[(j+capacity-1)%capacity];
            return Frame{a.l+fraction*(b.l-a.l),a.r+fraction*(b.r-a.r)};
        };
        const auto a=read(delay),b=read(delay+extra);
        l+=amount*(a.l-l)+longer*(b.l-a.l);
        r+=amount*(a.r-r)+longer*(b.r-a.r);
        cursor=(cursor+1)%capacity;
    }
};
