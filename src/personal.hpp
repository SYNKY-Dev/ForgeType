// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "voice_prior.hpp"

namespace typing::local {
// 10 ms hop, two-hop sine window, one hop of look-ahead. Reuses the
// 30 ms dry buffer. No allocation, file access, locks or I/O in the callback.
// Serialized only on explicit registration. No temporal state, audio or key data.
struct Weights {
    uint32_t schema=0, rate=0;
    float first[48][144]{}, hidden[48]{}, last[48][48]{}, bias[48]{};
    bool valid() const {
        if(schema!=1 || (rate!=44100 && rate!=48000)) return false;
        double norm=0;
        for(unsigned i=0;i<48;++i) {
            if(!(std::abs(hidden[i])<32 && std::abs(bias[i])<32))return false;
            for(float x:first[i]) { if(!(std::abs(x)<32))return false; norm+=x*x; }
            for(float x:last[i]) { if(!(std::abs(x)<32))return false; norm+=x*x; }
        }
        return norm>1 && norm<100000;
    }
};
static_assert(sizeof(Weights)==8+9312*sizeof(float));
class Personal {
    static constexpr int N=1024, B=48, F=3*B, K=48;
    static constexpr unsigned target=4096;
    struct Complex { float re,im; };
    Complex roots[N/2]{}, spectrum[2][N]{};
    int rev[N]{}, hop=0;
    float window[960]{}, lut[256]{}, previous[B]{}, tail[2][480]{};
    float suppressed[2][480]{};
    int remaining=0, veto=0;
    unsigned seen=0, steps=0;
    float envelope=0;
    uint32_t rng=91;
    uint32_t draw() {
        rng^=rng<<13; rng^=rng>>17; rng^=rng<<5;
        return rng;
    }
    float uniform() { return (draw()>>8)*(1.f/16777216.f); }
    // Each filter learns its own weights. Hidden layer with clipped ReLU
    // and independent per-band speech energy masks. No key labels.
    float a[K][F]{},b[K]{},c[B][K]{},d[B]{};
    static float logPower(float x) { return std::log(x+1.e-7f); }
    static void features(const float *power,float *x) {
        for(int j=0;j<B;++j) {
            float z=logPower(power[B+j]);
            x[j]=(z+5.f)*.21f;
            x[B+j]=(z-logPower(power[j]))*.28f;
            x[2*B+j]=(z-logPower(power[2*B+j]))*.28f;
        }
    }
    void predict(const float *x,float *hidden,float *y) const {
        for(int i=0;i<K;++i) {
            float t=b[i];
            for(int j=0;j<F;++j) t+=a[i][j]*x[j];
            hidden[i]=std::clamp(t,0.f,6.f);
        }
        for(int i=0;i<B;++i) {
            float t=d[i];
            for(int j=0;j<K;++j) t+=c[i][j]*hidden[j];
            y[i]=1.f/(1.f+std::exp(-std::clamp(t,-15.f,15.f)));
        }
    }
    void train(const float *key) {
        // Mix two independent short spectral sequences. Vary their levels,
        // and include both speech-only and typing-only examples.
        const auto &voice=examples[draw()%512];
        const float u=steps%6==1 ? 0.f : .4f+uniform()*1.45f;
        const float v=steps%4==0 ? 0.f : std::exp(4.2f*uniform()-2.7f);
        float mix[F],label[B],x[F],hidden[K],out[B],back[K]{};
        for(int i=0;i<F;++i) {
            float s=v*lut[voice[i]],k=u*key[i];
            mix[i]=s+k;
            if(i>=B && i<2*B) label[i-B]=(1.5f*s+1.e-8f)/(1.5f*s+k+1.e-8f);
        }
        features(mix,x);
        predict(x,hidden,out);
        const float rate=steps<2000 ? .003f : steps<7500 ? .0016f : .00065f;
        for(int i=0;i<B;++i) {
            float delta=std::clamp(out[i]-label[i],-1.f,1.f);
            for(int j=0;j<K;++j) {
                back[j]+=delta*c[i][j];
                c[i][j]-=rate*delta*hidden[j];
            }
            d[i]-=rate*delta;
        }
        for(int i=0;i<K;++i) if(hidden[i]>0 && hidden[i]<6) {
            float step=rate*std::clamp(back[i],-1.f,1.f);
            for(int j=0;j<F;++j) a[i][j]-=step*x[j];
            b[i]-=step;
        }
        ++steps;
    }
    void transform(Complex *x) const {
        for(int i=0;i<N;++i) if(i<rev[i]) std::swap(x[i],x[rev[i]]);
        for(int h=1;h<N;h*=2) for(int j=0;j<N;j+=2*h) for(int k=0;k<h;++k) {
            Complex w=roots[k*(N/2/h)],p=x[j+k],q=x[j+k+h];
            float r=w.re*q.re-w.im*q.im, i=w.re*q.im+w.im*q.re;
            x[j+k]={p.re+r,p.im+i}; x[j+k+h]={p.re-r,p.im-i};
        }
    }
    void analyze(const float *dry,int pos,Complex *z,float *dest,float weight) const {
        for(int i=0;i<hop*2;++i) {
            float x=dry[pos];
            z[i]={std::clamp(x,-1.f,1.f)*window[i],0.f};
            if(++pos==hop*3) pos=0;
        }
        std::fill(z+hop*2,z+N,Complex{});
        transform(z);
        for(int i=0;i<B;++i) {
            float p=0;
            for(int k=edges[i];k<edges[i+1];++k) p+=z[k].re*z[k].re+z[k].im*z[k].im;
            dest[i]+=weight*p/(edges[i+1]-edges[i]);
        }
    }
public:
    explicit Personal(int block):hop(block) {
        if(block!=480 && block!=441) {hop=0;return;}
        for(int i=0;i<2*hop;++i) window[i]=std::sin(3.141592654f*i/(2*hop));
        for(int i=0;i<N/2;++i) {
            float angle=6.283185307f*i/N;
            roots[i]={std::cos(angle),-std::sin(angle)};
        }
        for(int i=1;i<N;++i) rev[i]=(rev[i/2]>>1)|((i&1)<<(10-1));
        for(int i=0;i<256;++i) lut[i]=std::pow(10.f,(i-160)/16.f);
        reset();
    }
    void reset() {
        remaining=veto=0; envelope=0; seen=steps=0; rng=91;
        std::memset(tail,0,sizeof tail);
        std::memset(suppressed,0,sizeof suppressed);
        std::fill_n(previous,B,0.f);
        for(auto &row:a) for(float &x:row) x=(uniform()-.5f)*.24f;
        for(auto &row:c) for(float &x:row) x=(uniform()-.5f)*.25f;
        std::fill_n(b,K,0.f); std::fill_n(d,B,0.f);
    }
    bool snapshot(Weights &w) const {
        if(seen!=target)return false;
        w.schema=1; w.rate=hop*100;
        std::memcpy(w.first,a,sizeof a); std::memcpy(w.hidden,b,sizeof b);
        std::memcpy(w.last,c,sizeof c); std::memcpy(w.bias,d,sizeof d);
        return w.valid();
    }
    // Caller provides a previously validated snapshot from the control thread.
    void restore(const Weights &w) {
        reset();
        if(w.rate!=unsigned(hop*100) || w.schema!=1)return;
        std::memcpy(a,w.first,sizeof a); std::memcpy(b,w.hidden,sizeof b);
        std::memcpy(c,w.last,sizeof c); std::memcpy(d,w.bias,sizeof d);
        seen=target;
    }
    unsigned count() const {return seen;}
    unsigned percent() const {return seen*100/target;}
    void tick(bool pressed) {
        if(pressed) remaining=hop*15;
        float limit=std::min(1.f,remaining/(3.f*hop));
        envelope+=std::clamp(limit-envelope,-.025f,.042f);
        if(remaining>0) --remaining;
    }
    float filter(float dry,int channel,int index) const {
        if(envelope==0 || seen<=256) return dry;
        float delta=suppressed[channel][index]*envelope;
        return std::isfinite(delta) ? std::clamp(dry-delta,-1.f,1.f) : dry;
    }
    // pos indexes the next dry output hop. The two look-ahead hops are
    // already available; never peek at later OS notifications.
    void advance(const float *const *dry,int pos,int channels,float vad,bool micHit) {
        if(micHit) remaining=hop*15;
        float p[F]{}, x[F],hidden[K],y[B];
        std::copy_n(previous,B,p);
        Complex next[N];
        for(int ch=0;ch<channels;++ch) {
            analyze(dry[ch],pos,spectrum[ch],p+B,1.f/channels);
            analyze(dry[ch],(pos+hop)%(hop*3),next,p+2*B,1.f/channels);
        }
        std::copy_n(p+B,B,previous);
        float energy=0,high=0;
        for(int j=0;j<B;++j) {
            float total=p[B+j]*(edges[j+1]-edges[j]);
            energy+=total;
            if(edges[j]>=24) high+=total;
        }
        if(vad>.15f) veto=10; else if(veto) --veto;
        if(seen<target && !veto && remaining>hop*3 && energy>1.f && high>.12f && energy<5500.f) {
            for(int i=0;i<3;++i) train(p);
            ++seen;
        }
        if(seen<=256) return;
        features(p,x); predict(x,hidden,y);
        float fade=std::min(1.f,(seen-256)/768.f);
        float protect=.04f+.24f*std::clamp((vad-.3f)*2.f,0.f,1.f);
        float mask[B];
        for(int j=0;j<B;++j) {
            float keep=.76f*y[j]+.12f*(y[std::max(0,j-1)]+y[std::min(j+1,B-1)]);
            mask[j]=fade*(1.f-std::max(protect,keep));
        }
        for(int ch=0;ch<channels;++ch) {
            auto *z=spectrum[ch];
            // Conjugate the masked spectrum to invert with the same FFT.
            for(int j=0;j<B;++j) for(int k=edges[j];k<edges[j+1];++k) {
                z[k].re*=mask[j];z[k].im*=-mask[j];
                if(k && k<N/2) z[N-k]={z[k].re,-z[k].im};
            }
            transform(z);
            for(int i=0;i<hop;++i) {
                suppressed[ch][i]=tail[ch][i]+z[i].re*window[i]/N;
                tail[ch][i]=z[i+hop].re*window[i+hop]/N;
            }
        }
    }
};
} // namespace typing::local
