// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "features.hpp"
#include "weights.hpp"

namespace typing {
enum class Mode { Auto, Always, Silent };

class TypingDetector {
    Activity activity;
    struct Decision {
        int hold = 0, confirmation = 0;
        void tick() {
            if (hold) --hold;
            if (confirmation) --confirmation;
        }
    } base, alternate;
    static float score(Activity::Row x) {
        using namespace model;
        static_assert(sizeof(center)/sizeof(float) == Activity::Row{}.size());
        static_assert(sizeof(hidden) == 16*sizeof(center));
        for (size_t i=0; i<x.size(); ++i)
            x[i] = std::clamp((x[i]-center[i])*scale[i], -4.f, 4.f);
        float logit = intercept[0];
        for (int i=0; i<16; ++i) {
            float value = bias[i];
            for (size_t j=0; j<x.size(); ++j) value += hidden[i*x.size()+j]*x[j];
            logit += output[i]*std::tanh(value);
        }
        return logit;
    }
    // Track the quiet end of each 10 ms block rather than following
    // the clicks themselves. All level estimates are on the 48 kHz input.
    float noise = 2.e-8f, previous[2]{}, floor = 4.e-7f;
    void measure(const float *const *input,int channels) {
        float quiet=1;
        for (int m=0; m<10; ++m) {
            float energy=0;
            for (int c=0; c<channels; ++c) {
                float e=0;
                for(int k=48*m;k<48*m+48;++k) {
                    float x=input[c][k], d=x-previous[c];
                    e+=d*d;
                    previous[c]=x;
                }
                energy=std::max(energy,e/48);
            }
            quiet=std::min(quiet,energy);
        }
        // Fast recovery after speech, slow upward motion in a noisy room.
        noise+= (std::min(quiet,2.e-5f)-noise)*(quiet<noise?.16f:.012f);
        floor=std::clamp(12.f*noise,4.e-8f,3.e-6f);
    }
public:
    bool confident=false, plausibleHit=false;
    bool impact() const { return activity.impact; }
    bool sharp() const { return activity.sharp; }
    float edgeFloor() const { return floor; }
    bool feed(const float *const *input, int channels, int sensitivity, bool adjust=false, bool supported=false) {
        confident=plausibleHit=false;
        if (adjust) measure(input,channels);
        else floor=4.e-7f;
        sensitivity = std::clamp(sensitivity,1,5);
        const bool canAssist=adjust && sensitivity>=3 && sensitivity<5;
        base.tick();
        if (canAssist) alternate.tick();
        else alternate={};
        Activity::Row x;
        if (activity.feed(input, channels, x, floor)) {
            const float value = score(x);
            auto update = [&](Decision &decision, int level) {
                auto &hold = decision.hold;
                auto &confirmation = decision.confirmation;
                // Guard against sustained vowels, very short clicks and sparse
                // noises. These are log power ratios averaged over the run.
                float margin = .16f*(level-3);
                // Isolated clicks often arrive in pairs. Short runs must also
                // have a clear high-band resonance. Dense runs get more latitude.
                bool sparse = x[20] < 5;
                bool dense = x[20] >= 6 && x[21] < 125;
                bool plausible = x[1] < -2.3f+margin && x[2] > -4.9f-margin &&
                                 x[7] > -4.7f-margin && x[4] > -.6f-margin && x[21] < 230;
                if (sparse && level < 5)
                    plausible = plausible && x[4] > .1f-margin && x[5] > .1f-margin;
                constexpr float start[] = {3.4f,2.4f,1.55f,.75f,-.25f};
                float threshold = start[level-1];
                if (dense && x[1] < -3.2f) threshold -= .65f;
                if (adjust) {
                    // Limit adaptation to a single sensitivity step. A run of
                    // distinct, high-confidence impacts can also support a
                    // muffled microphone with a weak upper band.
                    float contrast=x[0]-std::log(noise+1.e-10f);
                    float bias=std::clamp((contrast-5.f)*.22f,-.65f,.65f);
                    if (!sparse) threshold-=bias;
                    if (!sparse && value>threshold+1.7f && contrast>4.f &&
                        x[1]<-2.6f && x[2]>-4.9f && x[4]>-.5f && x[7]>-6.4f && x[21]<210)
                        plausible=true;
                }
                // A fresh AI score is mandatory for extra hybrid starts.
                // Mere proximity to a sharp sound is insufficient.
                if ((level==sensitivity || supported) && plausible &&
                    value >= threshold - (sensitivity>=3 ? .35f : 0.f))
                    plausibleHit=true;
                bool strong=plausible && value>=threshold+1.7f;
                if (hold && value > threshold-1.6f) {
                    hold = 48;
                } else if (plausible && value >= threshold) {
                    // Accept a confident run or two supporting windows within 340 ms.
                    if (confirmation || strong) hold = 48;
                    confirmation = 34;
                }
                return strong;
            };
            confident=update(base,sensitivity);
            if (canAssist) {
                bool strong=update(alternate,5);
                confident=confident || (supported && strong);
            }
        }
        return base.hold || (canAssist && supported && alternate.hold);
    }
};
} // namespace typing
