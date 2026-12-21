// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

// A binary per-impact model, independent of the timing model. The training
// extractor uses exactly the same samples and feature math as the live bank.
namespace typing::tap {
constexpr int width=32;
using Features=std::array<float,width>;
inline float ratio(float x,float y) {
    return std::log(std::clamp((x+1.e-11f)/(y+1.e-11f),1.e-6f,1.e6f));
}

// read(t) returns the 48 samples of one millisecond, relative to the peak.
template<typename Read>
Features features(Read read) {
    Features f{};
    float p[72]{}, d[72]{};
    float prev=read(-20)[0], diff=0, peak=0, crest=0, power=0, edge=0, second=0;
    float lag[5]{}, hist[32]{};
    int crossing=0, n=0;
    for(int ms=-20;ms<52;++ms) {
        auto x=read(ms);
        for(int k=0;k<48;++k) {
            float a=x[k], b=a-prev;
            p[ms+20]+=a*a;
            d[ms+20]+=b*b;
            if(ms>=-3 && ms<8) {
                peak=std::max(peak,std::abs(a));
                crest=std::max(crest,std::abs(b));
                power+=a*a;
                edge+=b*b;
                second+=(b-diff)*(b-diff);
                crossing+=a*prev<0;
                for(int j=0;j<5;++j) {
                    constexpr int delays[]={2,4,6,9,15};
                    float v=a-hist[(n+32-delays[j])&31];
                    lag[j]+=v*v;
                }
            }
            hist[n++&31]=a;
            prev=a;
            diff=b;
        }
    }
    constexpr int boundaries[]={-20,-9,-3,-1,0,1,3,7,14,25,38,52};
    for(int i=0;i<11;++i) {
        float a=0,b=0;
        for(int j=boundaries[i]+20;j<boundaries[i+1]+20;++j) {
            a+=p[j]; b+=d[j];
        }
        f[2*i]=ratio(a,power);
        f[2*i+1]=ratio(b,edge);
    }
    f[22]=ratio(edge,power);
    f[23]=ratio(second,edge);
    f[24]=ratio(peak*peak,power);
    f[25]=ratio(crest*crest,edge);
    f[26]=crossing/528.f;
    for(int j=0;j<5;++j) f[27+j]=ratio(lag[j],power);
    return f;
}
} // namespace typing::tap
