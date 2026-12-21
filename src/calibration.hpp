// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "tap_features.hpp"
#include "tap_weights.hpp"
#include "timbre.hpp"

namespace typing {
// Audio thread only. The UI receives one integer, never PCM or key events.
class Calibration {
    static constexpr unsigned capacity = 100, minimum = 8;
    static constexpr int ms = 48, length = timbre::length, context = 240;
    struct Slice {
        float pcm[ms], high, power, peak, ac;
    };
    struct Tap {
        timbre::Profile profile;
        uint64_t eligible;
        bool used;
    };
    struct Voice {
        float pcm[length];
        int pos;
        float gain;
    };
    struct Storage {
        Slice ring[2][context];
        Tap taps[capacity];
        Voice voices[9]; // slot 1 holds the synthetic release, eight slots can overlap
    } data{};
    // Some clicky switches drive RNNoise's speech probability high for
    // several frames. Only admit such windows if transients dominate,
    // the low band stays weak, and there are quiet gaps between impacts.
    struct Evidence {
        float low, power, edge, peakEdge, vad;
    } contextStats[context/10]{};
    bool percussive() const {
        float edge=0, peak=0, power=0, low=0, minPower=1, voice=0;
        int sustained=0;
        for (const auto &b : contextStats) {
            edge += b.edge;
            peak = std::max(peak,b.peakEdge);
            low += b.low;
            power += b.power;
            minPower = std::min(minPower,b.power);
            voice += b.vad;
            if (b.vad>.98f) ++sustained;
        }
        return voice<20.f && sustained<9 && peak>edge*.045f && edge>power*.09f &&
               low<power*.067f && minPower*240.f<power;
    }
    static constexpr unsigned baseSize=timbre::Keyboard::size;
    // Slots [0,12) are immutable during registered playback. Up to 24
    // independent live profiles can rotate behind them, never onto disk.
    static constexpr unsigned liveLimit=baseSize+24;
    bool enrolled=false, learning=false, guided=false;
    float ambient=0;
    bool fits(const timbre::Profile &p) const {
        if(!timbre::valid(p)) return false;
        if(learning) {
            for(unsigned i=0;i<count;++i)
                if(timbre::similarity(p,data.taps[i].profile)>.998f) return false;
        }
        if(enrolled) {
            unsigned near=0;
            float best=0;
            for(unsigned i=0;i<baseSize;++i) {
                float s=timbre::similarity(p,data.taps[i].profile);
                near+=s>=.58f;
                best=std::max(best,s);
            }
            return best>=.72f && near>=2;
        }
        return true;
    }
    timbre::Generator generator;
    uint32_t rng;
    uint64_t clock = 0, nextCapture = 0;
    unsigned blocks = 0, count = 0, oldest = 0, last = capacity, release = 0;
    int veto = context/10, run = 0;
    bool detected[context/10]{}, nearby[context/10]{};
    int activityLeft = 0;
    unsigned tier = 0, denseBlocks = 0;
    int recent[3]{};
    float rumble[2]{};
    float minEdge = 1.e-6f;
    uint32_t random() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    }
    static float tapScore(tap::Features x) {
        using namespace tap_model;
        static_assert(sizeof(center)==sizeof(x) && sizeof(hidden)==16*sizeof(x));
        for (size_t i=0; i<x.size(); ++i)
            x[i]=std::clamp((x[i]-center[i])*scale[i],-4.f,4.f);
        float logit=intercept[0];
        for (int i=0;i<16;++i) {
            float v=bias[i];
            for (size_t j=0;j<x.size();++j) v+=hidden[i*x.size()+j]*x[j];
            logit+=output[i]*std::tanh(v);
        }
        return logit;
    }
    // Voting on all local peaks avoids cherry-picking a handful of
    // keyboard-like impacts in a long burst of chewing or applause.
    struct Vote { uint64_t when=0; float score=0; } votes[32]{};
    unsigned voteHead=0;
    bool consistent() const {
        unsigned total=0, positive=0, strong=0;
        for (const auto &v:votes) {
            if (!v.when || clock-v.when>400) continue;
            ++total;
            positive+=v.score>=.5f;
            strong+=v.score>=1.5f;
        }
        return total>=6 && positive*100>=total*45 && strong*8>=total;
    }
    // Look ahead only in the sampling branch. The microphone path never
    // waits for these checks. Learn only isolated attacks with quiet flanks.
    void analyze(int channels, int center, bool allow) {
        int best = center, channel = 0;
        float high = 0;
        for (int c=0; c<channels; ++c)
            for (int i=center; i<center+10; ++i)
                if (data.ring[c][i].high > high) {
                    high = data.ring[c][i].high;
                    best = i;
                    channel = c;
                }
        if (high < minEdge) return;
        auto at = [&](int offset) -> const Slice& {
            return data.ring[channel][(best + offset + context) % context];
        };
        // Reduce the effect of a steady fan / desk rumble on the energy
        // test. The VAD, model, and the live speech signal use raw audio.
        auto power = [&](int i) { return veto ? at(i).power : at(i).ac; };
        float background = 0, floor = 0, body = 0;
        for (int i=-16; i<=-5; ++i) {
            background += at(i).high;
            floor += power(i);
        }
        for (int i=-11; i<=11; ++i) {
            if (at(i).high > high) return;
            body = std::max(body, power(i));
        }
        auto features=tap::features([&](int t){ return at(t).pcm; });
        if (features[1]>=features[9]+.25f || features[5]>=features[9]+.35f) return;
        float score=tapScore(features);
        votes[voteHead]={clock,score};
        voteHead=(voteHead+1)%32;
        // Focused wizard pulses are anonymous. Only in this mode can an isolated,
        // strong, speech-free click substitute for a dense run of detector votes.
        if (!allow || score<(veto ? 1.f : .5f) || (!guided && !consistent())) return;
        if(guided && !consistent() && score<1.5f)return;
        // Reject sustained vowels, weak attacks and low-frequency thumps.
        if (high*12 < 10*background || body*12 < 7*floor || high < (veto ? .09f : .018f)*body) return;
        int begin = -8, end = 32;
        auto energy = [&](int i) { return power(i) + power(i+1) + power(i+2); };
        for (int i=-7; i<=-4; ++i)
            if (energy(i) < energy(begin)) begin = i;
        for (int i=33; i<=52; ++i) {
            if (at(i).high > .22f*high) break;
            if (energy(i-3) < energy(end-3)) end = i;
        }
        if (energy(end-3) > .22f*body) return;
        float peak = 0;
        for (int i=begin; i<end; ++i) {
            if (i>=24 && at(i).high > .22f*high) return;
            peak = std::max(peak,at(i).peak);
        }
        if (peak < std::clamp(3.f*std::sqrt(minEdge),.001f,.006f) || peak >= .98f) return;
        // An overall percussive window can still contain part of a word.
        // Apply a separate local voice veto, even on high-scoring impacts.
        int block=center/10;
        float speech=0;
        for(int k=-3;k<=6;++k) {
            float vad=contextStats[(block+context/10+k)%(context/10)].vad;
            if (!(vad<.35f)) return;
            speech+=vad;
        }
        if (speech>1.f) return;
        float onset=0, before=0, after=0;
        for (int j=0;j<11;++j) {
            onset+=at(j-2).ac;
            before+=at(j-16).ac;
            after+=at(j+12).ac;
        }
        if (onset<4.f*before || onset<1.35f*after) return;
        timbre::Profile profile{};
        if (!generator.learn(profile,[&](int t){return at(t).pcm;})) return;
        if ((learning || enrolled) && !fits(profile)) return;
        auto &tap = data.taps[oldest];
        tap = {};
        tap.profile=profile;
        tap.eligible = clock + 300; // quarantine before synthesis
        unsigned limit=enrolled ? liveLimit : capacity;
        if (++oldest==limit) oldest=enrolled ? baseSize : 0;
        count = std::min(limit,count+1);
        nextCapture = clock + (enrolled || count>=30 ? 100 : 6);
    }
    void play(unsigned slot, float level) {
        unsigned choices[capacity], n = 0;
        for (int pass=0; pass<2; ++pass) {
            for (unsigned i=0; i<count; ++i) {
                auto &tap = data.taps[i];
                if (tap.eligible>clock || i==last) continue;
                if (pass) tap.used = false;
                if (!tap.used) choices[n++] = i;
            }
            if (n) break;
        }
        if (!n) return;
        last = choices[random()%n];
        auto &tap = data.taps[last];
        tap.used = true;
        auto &v = data.voices[slot];
        unsigned other[capacity], available=0;
        for (unsigned i=0;i<count;++i)
            if (i!=last && data.taps[i].eligible<=clock) other[available++]=i;
        if (available<2) return;
        unsigned j=random()%available;
        unsigned k=(j+1+random()%(available-1))%available;
        // Anchor every registered strike in the original keyboard, even
        // when all 24 live slots have been updated many times.
        unsigned primary=last, second=other[j], third=other[k];
        if(enrolled && primary>=baseSize) {
            if(second<baseSize) std::swap(primary,second);
            else if(third<baseSize) std::swap(primary,third);
            else primary=random()%baseSize;
        }
        generator.synthesize(v.pcm,data.taps[primary].profile,data.taps[second].profile,
                             data.taps[third].profile,slot==1);
        v.pos = 0;
        v.gain = level * (.61f + (random()%380)*.001f);
    }
public:
    explicit Calibration(uint32_t seed) : generator(seed ^ 0xa34b923du), rng(seed ? seed : 1) { stopVoices(); }
    ~Calibration() {
        volatile unsigned char *p = reinterpret_cast<volatile unsigned char*>(&data);
        for (size_t i=0; i<sizeof(data); ++i) p[i] = 0;
    }
    void stopVoices() {
        release = 0;
        for (auto &v : data.voices) v.pos = length;
    }
    void clear() {
        if (clock || enrolled || learning) std::memset(&data,0,sizeof(data));
        guided=learning=false;
        ambient=0;
        enrolled=false;
        clock = nextCapture = 0;
        count = oldest = blocks = 0;
        last = capacity;
        denseBlocks = tier = 0;
        std::fill_n(recent,3,0);
        std::fill_n(votes,32,Vote{});
        voteHead=0;
        minEdge=1.e-6f;
        rumble[0]=rumble[1]=0;
        veto = context/10;
        run = 0;
        std::fill_n(contextStats,context/10,Evidence{});
        std::fill_n(detected,context/10,false);
        std::fill_n(nearby,context/10,false);
        activityLeft = 0;
        stopVoices();
    }
    unsigned copyTones(timbre::Keyboard &k) const {
        k={};
        if(!learning || blocks<800)return 0;
        unsigned i=0;
        while(i<count && i<baseSize && data.taps[i].eligible<=clock){
            k.hits[i]=data.taps[i].profile; ++i;
        }
        return i;
    }
    void beginRegistration(float edge,const timbre::Keyboard *seed=nullptr,unsigned accepted=0) {
        clear();
        learning=true;
        ambient=edge;
        if(seed && accepted<=baseSize){
            for(unsigned i=0;i<accepted;++i)data.taps[i].profile=seed->hits[i];
            count=oldest=accepted;
        }
    }
    bool exportKeyboard(timbre::Keyboard &k) const {
        if(!learning || blocks<800 || count!=baseSize || data.taps[count-1].eligible>clock) return false;
        for(unsigned i=0;i<baseSize;++i) k.hits[i]=data.taps[i].profile;
        return k.valid();
    }
    bool registered() const { return enrolled; }
    // Caller passes a previously validated immutable snapshot.
    void restore(const timbre::Keyboard &k) {
        clear();
        learning=false;
        ambient=0;
        for(unsigned i=0;i<baseSize;++i) data.taps[i].profile=k.hits[i];
        count=oldest=baseSize;
        blocks=800;
        tier=3;
        enrolled=true;
    }
    void capture(const float *const *frames, int channels, bool typing,
                 bool confident=false, float edgeFloor=4.e-7f,
                 bool hybrid=false, bool pulse=false) {
        minEdge=2.5f*std::max(edgeFloor,ambient);
        for (int &r:recent) if (r) --r;
        if (confident) {
            recent[2]=recent[1];
            recent[1]=recent[0];
            recent[0]=64;
        }
        int block = int(clock % (context/10));
        // The candidate is inspected 120 ms later. Mark the actual audio
        // block, not the detection hold or the time of the later decision.
        if (pulse) {
            activityLeft = 11;
            for (int j=1; j<=5; ++j) nearby[(block+context/10-j)%(context/10)] = true;
        }
        nearby[block] = !hybrid || activityLeft > 0;
        if (activityLeft) --activityLeft;
        guided=learning && hybrid;
        detected[block] = typing;
        run = typing ? std::min(150,run+1) : 0;
        auto &stat = contextStats[block];
        stat = {};
        for (int c=0; c<channels; ++c) {
            auto &ring = data.ring[c];
            float prev = ring[(block*10+context-1)%context].pcm[ms-1];
            const float *p = frames[c];
            for (int j=0; j<10; ++j) {
                auto &slice = ring[block*10+j];
                float h=0, power=0, peak=0, sum=0, ac=0;
                for (float &x : slice.pcm) {
                    x = *p++;
                    h += (x-prev)*(x-prev);
                    power += x*x;
                    sum += x;
                    rumble[c]+=.033f*(x-rumble[c]);
                    ac+=(x-rumble[c])*(x-rumble[c]);
                    peak = std::max(peak,std::abs(x));
                    prev = x;
                }
                slice.high = h/ms;
                slice.power = power/ms;
                slice.ac = ac/ms;
                slice.peak = peak;
                stat.low += sum*sum/(ms*ms);
                stat.power += slice.power;
                stat.edge += slice.high;
                stat.peakEdge = std::max(stat.peakEdge,slice.high);
            }
        }
    }
    void finish(int channels, float voice) {
        contextStats[clock % (context/10)].vad=voice;
        if (!(voice < .15f)) veto = context/10;
        else if (veto) --veto;
        ++clock;
        // 110 ms before, 120 ms after. Use a stricter spectral guard
        // when the speech detector is uncertain about a click train.
        int center = int((clock+11) % (context/10));
        bool allow=false;
        if (clock>=context/10 && (guided || detected[center]) && nearby[center]) {
            bool clean=!veto || percussive();
            // Confidence may advance the timer, never bypass sampling checks.
            bool support=recent[2] && contextStats[center].vad<.15f;
            if (blocks<800 && (clean || support)) ++blocks;
            allow=clean && (guided || run>=(tier && !learning ? 150 : 50)) && clock>=nextCapture &&
                  (!learning || count<baseSize);
        }
        if (clock>=context/10) analyze(channels,center*10,allow);
        if (tier<3 && blocks==800 && count>=minimum) {
            unsigned mature=0;
            for (unsigned i=0;i<count;++i) mature+=data.taps[i].eligible<=clock;
            tier=mature>=30 ? 3 : mature>=16 ? 2 : mature>=minimum ? 1 : 0;
        }
    }
    unsigned status() const { return blocks/100 + 10*count + 2000*tier; }
    static unsigned seconds(unsigned value) { return value%10; }
    static unsigned size(unsigned value) { return value%2000/10; }
    static unsigned percent(unsigned value) {
        constexpr unsigned shares[]={0,30,70,100};
        return shares[std::min(value/2000,3u)];
    }
    static bool ready(unsigned value) { return value>=2000; }
    bool ready() const { return tier!=0; }
    // Only sustained, dense typing can unlock the extra sensitivity.
    // The short window is checked again for every subsequent burst.
    bool updateAssist(bool enabled) {
        if (!enabled) {
            denseBlocks=0;
            return false;
        }
        // Called once per 10 ms block. The latch lives until reset or opt-out.
        constexpr unsigned required=300;
        unsigned total=0, positive=0, strong=0;
        unsigned recent=0, hits=0, high=0;
        for (const auto &v:votes) {
            if (!v.when || clock-v.when>200) continue;
            ++total;
            positive+=v.score>=.5f;
            strong+=v.score>=1.5f;
            if (clock-v.when<=100) {
                ++recent;
                hits+=v.score>=.5f;
                high+=v.score>=1.5f;
            }
        }
        if (denseBlocks<required) {
            if (total>=24 && positive>=12 && strong>=4) ++denseBlocks;
            else denseBlocks=0;
        }
        if (denseBlocks<required || recent<12 || hits<4 || high<2) return false;
        // Do not add a trigger during sustained speech.
        float voice=0;
        for (const auto &b:contextStats) voice+=b.vad;
        return voice<.5f*(context/10);
    }
    bool useTap() { return tier && random()%100<percent(status()); }
    float next(unsigned strikes) {
        if (!tier) return 0;
        if (release && !--release && data.voices[1].pos>=length)
            play(1,.36f+(random()%340)*.001f);
        for (unsigned i=0;i<strikes;++i) {
            unsigned slot=0;
            for (unsigned j=2;j<9;++j)
                if (data.voices[j].pos>data.voices[slot].pos) slot=j;
            play(slot,1.f);
            release = random()%5 ? 1860+random()%1770 : 0;
        }
        float result=0;
        for (auto &v : data.voices)
            if (v.pos<length) result += v.pcm[v.pos++] * v.gain;
        return std::clamp(result,-1.f,1.f);
    }
};
} // namespace typing
