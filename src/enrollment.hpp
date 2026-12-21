// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "engine.hpp"
#include <array>

namespace typing {
// Shared by the first-run window and offline tests. Consume interleaved
// samples, never keystrokes. No microphone signal is returned to the UI.
class Enrollment {
    Engine engine;
    const int channels, block;
    PressBlock press{};
    Settings options{};
    local::Weights weights{};
    unsigned count=0, activeBlocks=0, speechBlocks=0;
    bool pending=false;
    timbre::Keyboard start{};
    unsigned initial=0;
    float samples[2][480]{};
    unsigned frames=0;
    int cursor=0;
    std::array<float,300> background{}, edges{};
    float level=0, room=0;
    timbre::Keyboard result{};
public:
    enum Stage { Quiet, Type, Done, Loud, Timeout, Error };
private:
    Stage state=Quiet;
    void step() {
        press.size=0;
        if(pending && state==Type) {press.offset[0]=0; press.size=1;}
        pending=false;
        float energy=0, edge=0;
        for(int c=0;c<channels;++c) {
            float x=0,d=0;
            for(int i=0;i<block;++i) {
                float value=samples[c][i];
                x+=value*value;
                if(i) {
                    float diff=value-samples[c][i-1];
                    d+=diff*diff;
                }
            }
            energy=std::max(energy,x/block);
            edge=std::max(edge,d/block);
        }
        level=std::max(level*.94f,std::sqrt(energy));
        if(state==Quiet) {
            background[frames]=energy;
            edges[frames]=edge;
            // Prime the detector and VAD with these three seconds, then
            // discard any pre-registration candidates before collection.
            float *p[]={samples[0],samples[1]};
            engine.process(p,block,options);
            if(++frames==background.size()) {
                // Use a percentile to tolerate a click on the Start button.
                std::sort(background.begin(),background.end());
                std::sort(edges.begin(),edges.end());
                room=std::sqrt(background[269]);
                if(room>.022f) { state=Loud; return; }
                engine.beginRegistration(std::clamp(2.f*edges[149],0.f,3.e-6f),&start,initial);
                state=Type;
            }
            return;
        }
        float *p[]={samples[0],samples[1]};
        engine.process(p,block,options);
        ++frames;
        if(press.size)++activeBlocks;
        if(engine.speaking())++speechBlocks;
        if((frames%10)==0 && engine.aiPercent()==100 && activeBlocks>=80 &&
           speechBlocks*5<frames-300 && engine.exportModel(weights)) {
            count=engine.exportTones(result);
            if(count==12 || frames>=12300)state=Done;
        }
        if(frames>=12300 && state==Type)state=Timeout;
    }
public:
    Enrollment(int rate,int n) : engine(rate,n,123),channels(n),block(rate/100) {
        options.presses=&press;
        options.output=MixMode::Personal;
        if(!engine.valid()) state=Error;
    }
    // A window-local edge only. Never pass a key name or text into the engine.
    void signal() { if(state==Type)pending=true; }
    void resume(const timbre::Keyboard &k,unsigned n,const local::Weights &model) {
        if(state!=Quiet || frames || n>=12 || model.rate!=unsigned(block*100) || !model.valid())return;
        start=k;initial=n;
        engine.setKeyboard(nullptr,&model);
    }
    unsigned aiPercent() const {return engine.aiPercent();}
    unsigned accepted() const {return count;}
    bool voiced() const {return frames>600 && speechBlocks*5>=frames-300;}
    unsigned signals() const {return activeBlocks;}
    const local::Weights *model()const {return state==Done ? &weights : nullptr;}
    const timbre::Keyboard &tones()const {return result;}
    bool running() const { return state==Quiet || state==Type; }
    Stage stage() const { return state; }
    unsigned elapsed() const { return frames; }
    unsigned status() const { return engine.status(); }
    float inputLevel() const { return level; }
    float noise() const { return room; }
    const timbre::Keyboard *keyboard() const { return state==Done && count==12 ? &result : nullptr; }
    void feed(const float *p,unsigned n) {
        while(n-- && running()) {
            for(int c=0;c<channels;++c) {
                float v=p ? *p++ : 0;
                samples[c][cursor]=std::isfinite(v) ? std::clamp(v,-1.f,1.f) : 0;
            }
            if(++cursor==block) { step(); cursor=0; }
        }
    }
};

// Only the generated waveform reaches local preview. No capture device,
// sample files or recently typed rhythm are used here.
inline void preview(const timbre::Keyboard &k,short *output,int size,uint32_t seed) {
    auto synth=std::make_unique<Calibration>(seed);
    synth->restore(k);
    int due=4800;
    for(int i=0;i<size;++i) {
        bool hit=i==due;
        if(hit) {
            seed=1664525u*seed+1013904223u;
            due+=4800+int(seed%4150)+(seed%7==0 ? 8500 : 0);
        }
        float ramp=std::min(1.f,(size-i)/1440.f);
        output[i]=short(std::clamp(synth->next(hit),-1.f,1.f)*8000*ramp);
    }
}
} // namespace typing
