// SPDX-License-Identifier: GPL-2.0-or-later
#include "tap_features.hpp"
#include <vector>

extern "C" __declspec(dllexport) int extract_taps(const float *x,int ms,float *out) {
    using namespace typing::tap;
    std::vector<float> edge(ms);
    float prev=0;
    for(int i=0;i<ms;++i) {
        for(int j=0;j<48;++j) {
            float value=x[i*48+j], diff=value-prev;
            edge[i]+=diff*diff;
            prev=value;
        }
    }
    int n=0;
    for(int i=20;i+52<=ms;++i) {
        if(edge[i]<48*1.e-8f) continue;
        if(std::max_element(edge.begin()+i-11,edge.begin()+i+12)!=edge.begin()+i) continue;
        auto row=features([&](int t){return x+48*(i+t);});
        std::copy(row.begin(),row.end(),out+n*width);
        ++n;
    }
    return n;
}
