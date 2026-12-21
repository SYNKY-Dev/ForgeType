// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <rnnoise.h>
#include "detector.hpp"
#include "hybrid.hpp"
#include "calibration.hpp"
#include "personal.hpp"
#include <memory>
#include "keyveil/KeyVeil.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace typing {
// Independent clock for mic-only Auto and Always. Linked Auto bypasses this clock.
class Keys {
    uint32_t state;
    int wait = 9600, remaining = 0;
    keyveil::Acoustics &sound;
    Calibration &bank;
    float tempo = 1;
    float uniform() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (state >> 8) * (1.f / 16777216.f);
    }
public:
    Keys(uint32_t seed, keyveil::Acoustics &s, Calibration &b) : state(seed ? seed : 1), sound(s), bank(b) {}
    void start(bool automatic) {
        remaining = 0;
        reset();
        sound.clearVoices();
        wait = automatic ? 1440 + int(2880 * uniform()) : 9600;
    }
    void reset() {
        bank.stopVoices();
    }
    int tailBlocks() { return 8 + int(21 * uniform()); }
    float next(int pace, bool automatic, unsigned profile, unsigned code) {
        bool strike = --wait <= 0;
        if (strike) {
            if (!remaining) {
                remaining = 4 + int(11 * uniform());
                tempo = .82f + .29f * uniform();
            }
            float gap = std::max(.073f, tempo * (.68f+.62f*uniform()) / pace);
            wait = --remaining ? int(gap * 48000)
                               : int(48000 * (automatic ? .18f + .19f * uniform() : .65f + 2.8f * uniform()));
        }
        // Select one source per stroke. Let the preceding release finish
        // when switching between the library and personalized synthesis.
        bool personalized=strike && bank.useTap();
        float result=bank.next(personalized)+sound.next(strike && !personalized,profile,code);
        return std::clamp(result,-1.f,1.f);
    }
};

// Extra strikes use an independent clock and only run during a short
// typing session. Real presses always win, including on a due frame.
// No input history, allocation or callbacks on the audio thread.
class GapTaps {
    uint32_t rng;
    const int rate;
    int remaining=0, wait=0;
    unsigned draw() {
        rng^=rng<<13;
        rng^=rng>>17;
        rng^=rng<<5;
        return rng;
    }
    int frames(int lowMs,int highMs) {
        int low=rate*lowMs/1000, high=rate*highMs/1000;
        return low+int(draw()%unsigned(high-low+1));
    }
    int interval() {
        return draw()%6 ? frames(62,142) : frames(143,245);
    }
public:
    GapTaps(int hz,uint32_t seed) : rng(seed==0xb6c62a11u ? 1 : seed^0xb6c62a11u), rate(hz) {}
    void clear() { remaining=wait=0; }
    bool step(bool pressed) {
        if (pressed) {
            remaining=remaining ? frames(480,1100) : frames(240,430);
            wait=interval();
            return false;
        }
        if (!remaining || !--remaining || --wait>0) return false;
        wait=interval();
        return true;
    }
};

// C and D keep the dry input at unity. Filtered retains the 0.11 signal path.
enum class MixMode { Filtered=0, Soft=1, Balanced=2, Personal=3 };
inline MixMode mixMode(long long value) {
    return value==3 ? MixMode::Personal : value==1 ? MixMode::Soft : value==2 ? MixMode::Balanced : MixMode::Filtered;
}
inline float overlayGain(MixMode mode) {
    // Fixed reference gain of the listening trial, never driven by speech.
    constexpr float balanced=3.75840894f;
    return balanced * (mode==MixMode::Soft ? .501187234f : 1.f);
}
inline float overlaySum(float dry,float tap) {
    // Preserve upstream float overs. For full-scale peaks limit only the added layer.
    if (std::abs(dry)>=1.f || tap==0.f) return dry;
    return dry+std::clamp(tap,-1.f-dry,1.f-dry);
}
struct Settings {
    float volume = .03162278f; // -30 dBFS peak
    int pace = 6;
    bool gate = true, soften = true;
    Mode mode = Mode::Auto;
    int sensitivity = 3;
    unsigned profile = 0, tone = 0;
    bool adaptive = true, autoSensitivity = true;
    const PressBlock *presses = nullptr;
    bool extraTaps = true;
    MixMode output = MixMode::Filtered;
    float overlayTrim = 1.f;
};

class Engine {
    // Measure short high-frequency spikes on the input. RNNoise already delays
    // audio by 20 ms, so both flanks are available without more buffering.
    struct Impacts {
        float energy[50]{}, last = 0, diff = 0, gain = 1, low = 0;
        void push(const float *x) {
            std::memmove(energy, energy+10, 40*sizeof(float));
            for (int ms = 40; ms < 50; ++ms) {
                float e = 0;
                for (int i = 0; i < 48; ++i) {
                    float a = *x++ / 32768.f;
                    float d = a - last;
                    e += (d-diff)*(d-diff);
                    diff = d;
                    last = a;
                }
                energy[ms] = e / 48.f;
            }
        }
        float target(int ms) const {
            int t = ms + 20;
            float peak = 0, floor = 0;
            for (int j = -4; j <= 1; ++j) peak = std::max(peak, energy[t+j]);
            for (int j = 7; j <= 13; ++j) floor += energy[t-j] + energy[t+j];
            float ratio = peak / (floor / 14.f + .000016f);
            return 1.f - .83f * std::clamp((ratio-10.f)/50.f, 0.f, 1.f);
        }
    };
    struct Channel {
        // Three native-rate 10 ms blocks, aligned with the existing output clock.
        float dry[3*480]{};
        Impacts impact;
        DenoiseState *net = nullptr;
        float in[480]{}, out[480]{};
        float gain = 0;
        int hold = 0;
        ~Channel() { std::free(net); }
    } ch[2];
    keyveil::Acoustics sound;
    std::unique_ptr<Calibration> bank;
    std::unique_ptr<local::Personal> personalAI;
    bool usingAI=false, micCandidate=false, lastSpeech=false;
    local::Weights savedAI{};
    bool activeProfile=false;
    void resetAI() {
        activeProfile=usingAI && savedAI.schema==1 && savedAI.rate==unsigned(block*100);
        if(activeProfile)personalAI->restore(savedAI);
        else personalAI->reset();
    }
    timbre::Keyboard reference{};
    bool hasReference=false;
    Keys keys;
    GapTaps gaps;
    bool adaptive = false, skipPartial = false;
    int channels = 0, block = 0, cursor = 0, dryPos = 0;
    TypingDetector detector;
    Hybrid hybrid;
    bool linked = false, pulse = false;
    Mode mode = Mode::Silent;
    bool playing = false;
    int tail = 0;
    float mix = 0, clicks[480]{};
    std::atomic<bool> ready{false};

    static float sample(const float *x, int size, int i, int count) {
        if (size == count) return x[i];
        int n = i * size, j = n / count;
        return x[j] + (x[std::min(j+1, size-1)] - x[j]) * ((n % count) / float(count));
    }
    // Run the 48 kHz synthesizers on the delayed output timeline. A press
    // always starts on this frame, without a detector decision or burst.
    int phase=0;
    float direct(unsigned strikes,const Settings &s) {
        unsigned personal=0;
        for (unsigned k=0;k<strikes;++k) personal+=bank->useTap();
        float x=bank->next(personal)+sound.next(strikes-personal,s.profile,s.tone);
        phase+=480-block;
        if (phase>=block) {
            phase-=block;
            x=.5f*(x+bank->next(0)+sound.next(0,s.profile,s.tone));
        }
        return s.volume*std::clamp(x,-1.f,1.f);
    }
    void clearSynth(Mode next) {
        sound.clearVoices();
        keys.reset();
        gaps.clear();
        phase = 0;
        mode = next;
        detector = {};
        hybrid = {};
        pulse = false;
        playing = false;
        tail = 0;
        mix = 0;
        std::fill_n(clicks, 480, 0.f);
    }
    void synthesize(Settings s, const float *const *input) {
        if (mode == Mode::Silent) return;
        bool automatic = mode == Mode::Auto;
        bool enabled = adaptive && s.autoSensitivity && s.sensitivity>=3 && s.sensitivity<5;
        bool supported = bank->updateAssist(enabled);
        bool typing = (automatic || adaptive) &&
                      detector.feed(input, channels, s.sensitivity, s.autoSensitivity, supported);
        // Coincidence is used only for enrollment and extra softening.
        if (linked) {
            bool candidate = detector.plausibleHit || (typing && detector.impact());
            typing = hybrid.step(pulse, candidate, detector.confident, detector.sharp());
        }
        if (adaptive && !skipPartial)
            bank->capture(input, channels, typing, detector.confident, detector.edgeFloor(), linked, pulse);
        pulse = false;
        micCandidate=!linked && (detector.plausibleHit || (typing && detector.impact()));
        if (linked) return;
        bool run = !automatic || typing;
        if (run) {
            if (!playing) keys.start(automatic);
            tail = 0;
            playing = true;
        } else if (playing) {
            if (tail == 0) tail = keys.tailBlocks();
            if (--tail == 0) playing = false;
        }
        float generated[480];
        for (float &x : generated) {
            mix += .005f * ((playing ? s.volume : 0.f) - mix);
            if (mix < 1e-8f) mix = 0;
            x = mix > 0 ? keys.next(std::clamp(s.pace, 3, 9), automatic, s.profile, s.tone) * mix : 0.f;
        }
        for (int i = 0; i < block; ++i) clicks[i] = sample(generated, 480, i, block);
    }
    void render(Settings s) {
        float buffers[2][480];
        const float *input[] = {buffers[0], buffers[1]};
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < 480; ++i)
                buffers[c][i] = sample(ch[c].in, block, i, 480);
        float quick[10];
        sound.measure(input, channels, quick);
        synthesize(s, input);
        float speechProbability = 0;
        for (int c = 0; c < channels; ++c) {
            auto &v = ch[c];
            float *frame = buffers[c];
            for (auto &x : buffers[c]) x *= 32768.f;
            v.impact.push(frame);
            float voice = rnnoise_process_frame(v.net, frame, frame);
            speechProbability = std::max(speechProbability, std::isfinite(voice) ? voice : 1.f);
            // Hold the gate across syllable gaps. Never blend the dry track back.
            if (voice >= .32f) v.hold = 22;
            else if (v.hold) --v.hold;
            float target = (!s.gate || v.hold) ? 1.f : 0.f;
            float transient = 1;
            for (int i = 0; i < 480; ++i) {
                // Take the stronger attenuation once instead of stacking two filters.
                if (s.soften && i % 48 == 0) {
                    transient = std::min(quick[i / 48], v.impact.target(i / 48));
                    // Only deepen a cut the audio path already requested.
                    // Never gate the whole voice in response to keyboard activity.
                    if (linked && hybrid.matchedNow && voice < .32f)
                        transient = std::max(.10f, 1.f - 1.2f*(1.f-transient));
                }
                float &g = v.impact.gain;
                g += (transient - g) * (transient < g ? .07f : .006f);
                v.gain += (target - v.gain) * (target > v.gain ? .025f : .002f);
                if (v.gain < 1e-6f) v.gain = 0;
                float &low = v.impact.low;
                low += .105f * (frame[i] - low);
                float speech = g * frame[i] + (1.f - g) * .90f * low;
                float y = v.gain * speech / 32768.f;
                frame[i] = std::isfinite(y) ? std::clamp(y, -1.f, 1.f) : 0;
            }
            for (int i = 0; i < block; ++i) v.out[i] = sample(frame, 480, i, block);
        }
        lastSpeech=speechProbability>.35f;
        if(usingAI) {
            const float *ring[]={ch[0].dry,ch[1].dry};
            personalAI->advance(ring,dryPos,channels,speechProbability,micCandidate);
        }
        if (adaptive && !skipPartial) bank->finish(channels,speechProbability);
        skipPartial = false;
    }
public:
    Engine(int hz, int count, uint32_t seed) :
        sound(seed), bank(std::make_unique<Calibration>(seed ^ 0x1af3ba9du)),
        personalAI(std::make_unique<local::Personal>(hz/100)),
        keys(seed, sound, *bank), gaps(hz,seed), channels(count), block(hz / 100) {
        if ((hz != 48000 && hz != 44100) || count < 1 || count > 2) return;
        for (int i = 0; i < count; ++i) {
            ch[i].net = static_cast<DenoiseState *>(std::malloc(rnnoise_get_size()));
            if (!ch[i].net) return;
        }
        reset();
    }
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;
    bool valid() const { return ready; }
    unsigned aiFrames() const {return personalAI->count();}
    unsigned aiPercent() const {return personalAI->percent();}
    unsigned status() const { return bank->status(); }
    bool registered() const { return bank->registered(); }
    void beginRegistration(float edge,const timbre::Keyboard *seed=nullptr,unsigned count=0) {
        bank->beginRegistration(edge,seed,count);
    }
    unsigned exportTones(timbre::Keyboard &k) const {return bank->copyTones(k);}
    bool exportModel(local::Weights &w) const { return personalAI->snapshot(w); }
    bool speaking() const {return lastSpeech;}
    bool restoredAI() const {return activeProfile;}
    bool exportKeyboard(timbre::Keyboard &k) const { return bank->exportKeyboard(k); }
    // Runs between packets. The control path does validation and I/O.
    void setKeyboard(const timbre::Keyboard *k, const local::Weights *w=nullptr) {
        if(w) savedAI=*w; else savedAI={};
        forget();
        hasReference=k!=nullptr;
        if(k) reference=*k;
        else reference={};
    }
    void forget() {
        resetAI();
        micCandidate=false;
        bank->clear();
        hybrid = {};
        pulse = false;
        sound.clearVoices();
        keys.reset();
        gaps.clear();
        skipPartial = cursor != 0;
        std::fill_n(clicks, 480, 0.f);
    }
    void reset() {
        cursor = 0;
        dryPos = 0;
        forget();
        adaptive = false;
        sound.reset();
        clearSynth(Mode::Silent);
        for (auto &v : ch) {
            if (!v.net) continue;
            if (rnnoise_init(v.net, nullptr) != 0) { ready = false; return; }
            std::fill_n(v.in, 480, 0.f);
            std::fill_n(v.dry, 3*480, 0.f);
            std::fill_n(v.out, 480, 0.f);
            v.impact = {};
            v.gain = 0;
            v.hold = 0;
        }
        ready = (channels == 1 || channels == 2) && ch[0].net && ch[channels-1].net;
    }
    unsigned process(float **planes, uint32_t frames, Settings s) {
        if (!ready) return 0;
        // Clear only synthesis on mode change, preserving buffered speech.
        bool useHint = s.mode == Mode::Auto && s.presses != nullptr;
        if (linked != useHint) {
            linked = useHint;
            forget();
            clearSynth(s.mode);
        } else if (mode != s.mode) clearSynth(s.mode);
        bool collect = s.adaptive && mode != Mode::Silent;
        if (adaptive != collect) {
            forget();
            adaptive = collect;
        }
        if (collect && hasReference && !bank->registered()) bank->restore(reference);
        if (!s.extraTaps) gaps.clear();
        const bool overlay=s.output!=MixMode::Filtered && mode!=Mode::Silent;
        const bool requested=collect && s.output==MixMode::Personal;
        if(requested!=usingAI) {
            usingAI=requested;
            resetAI();
        }
        const float multiplier=overlayGain(s.output)*s.overlayTrim;
        // Preserve the legacy peak control for Filtered. C/D have a separate trim.
        if (overlay) s.volume=Settings{}.volume;
        unsigned consumed=0;
        for (uint32_t i = 0; i < frames; ++i) {
            float tap=clicks[cursor];
            bool realPress=false;
            if (linked) {
                unsigned begin=consumed;
                while (consumed<s.presses->size && s.presses->offset[consumed]==i) ++consumed;
                unsigned real=consumed-begin;
                realPress=real!=0;
                pulse |= real!=0; // Only OS presses can assist detection and learning.
                bool extra=s.extraTaps && gaps.step(real!=0);
                tap=direct(real+unsigned(extra),s);
            }
            if(usingAI) personalAI->tick(realPress);
            for (int c = 0; c < channels; ++c) {
                float x = planes[c][i];
                ch[c].in[cursor] = std::isfinite(x) ? std::clamp(x, -1.f, 1.f) : 0.f;
                float dry=ch[c].dry[dryPos];
                ch[c].dry[dryPos]=std::isfinite(x) ? x : 0.f;
                if(usingAI) dry=personalAI->filter(dry,c,cursor);
                planes[c][i] = overlay ? overlaySum(dry,tap*multiplier)
                                       : std::clamp(ch[c].out[cursor] + tap, -1.f, 1.f);
            }
            if (++dryPos==3*block) dryPos=0;
            if (++cursor == block) {
                cursor = 0;
                render(s);
            }
        }
        return consumed;
    }
};
} // namespace typing
