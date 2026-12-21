// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace typing::timbre {
// The analysis rate is always 48 kHz. Keep only coarse, normalized band
// energies. A profile has neither samples nor phases nor a key identity.
inline constexpr int length = 2880;
inline constexpr int bins[] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,
    26,28,30,32,34,36,38,40,43,46,49,52,55,58,62,67,72,78,85,93,102,
    113,126,140,156,174,194,216
};
inline constexpr int bands = sizeof(bins)/sizeof(int)-1;
struct Profile {
    float power[4][bands];
};
static_assert(sizeof(Profile)<1024);

// Each row stores power per FFT bin. Compare the two attack spectra,
// independent of gain. The decay is allowed to change with the room.
inline float similarity(const Profile &a,const Profile &b) {
    float dot=0, x=0, y=0;
    for(int i=0;i<2;++i) for(int j=0;j<bands;++j) {
        float w=float(bins[j+1]-bins[j])*(i ? .5f : 1.f);
        float u=a.power[i][j],v=b.power[i][j];
        dot+=w*std::sqrt(u*v);
        x+=w*u;
        y+=w*v;
    }
    return dot/std::sqrt(std::max(x*y,1.e-12f));
}
inline bool valid(const Profile &p) {
    float sum=0;
    for(const auto &row:p.power) for(float v:row)
        if(!(v>=0.f && v<=1.f)) return false;
    for(int j=0;j<bands;++j)
        sum+=p.power[0][j]*float(bins[j+1]-bins[j]);
    return std::abs(sum-1.f)<.001f;
}
struct Keyboard {
    static constexpr unsigned size=12;
    Profile hits[size];
    bool valid() const {
        for(unsigned i=0;i<size;++i) {
            if(!timbre::valid(hits[i])) return false;
            for(unsigned j=0;j<i;++j)
                if(similarity(hits[i],hits[j])>.998f) return false;
        }
        return true;
    }
};

class Generator {
    static constexpr int n=512, half=n/2;
    struct Complex { float re,im; };
    Complex roots[half];
    int reversed[n];
    uint32_t rng;
    float draw() {
        rng^=rng<<13; rng^=rng>>17; rng^=rng<<5;
        return (rng>>8)*(1.f/16777216.f);
    }
    // Fixed-size radix-two FFT. The same transform of a conjugate-symmetric
    // spectrum gives a time-reversed real signal, normalized at output.
    void transform(Complex *x) const {
        for(int i=0;i<n;++i) if (i<reversed[i]) std::swap(x[i],x[reversed[i]]);
        for(int h=1;h<n;h*=2) {
            for(int start=0;start<n;start+=2*h) {
                for(int k=0;k<h;++k) {
                    Complex w=roots[k*(half/h)], a=x[start+k], b=x[start+h+k];
                    Complex t{w.re*b.re-w.im*b.im,w.im*b.re+w.re*b.im};
                    x[start+k]={a.re+t.re,a.im+t.im};
                    x[start+h+k]={a.re-t.re,a.im-t.im};
                }
            }
        }
    }
    template<class Read>
    void spectrum(Read read, int start, float *dest) const {
        Complex x[n]{};
        float mean=0;
        for (int i=0;i<n;++i) {
            float s=read(start+i/48)[i%48];
            x[i].re=s;
            mean+=s/n;
        }
        for (int i=0;i<n;++i) {
            float edge=std::min(1.f,std::min(i,n-1-i)/80.f);
            x[i].re=(x[i].re-mean)*edge;
        }
        transform(x);
        for(int j=0;j<bands;++j) {
            float p=0;
            for (int k=bins[j];k<bins[j+1];++k)
                p+=x[k].re*x[k].re+x[k].im*x[k].im;
            dest[j]=p/(bins[j+1]-bins[j]);
        }
    }
public:
    explicit Generator(uint32_t seed) : rng(seed ? seed : 1) {
        for (int k=0;k<half;++k) {
            float angle=6.283185307f*k/n;
            roots[k]={std::cos(angle),-std::sin(angle)};
        }
        for(int k=0;k<n;++k) {
            int r=0;
            for(int bit=1;bit<n;bit*=2) r=2*r+int((k&bit)!=0);
            reversed[k]=r;
        }
    }
    template<class Read>
    bool learn(Profile &p, Read read) const {
        float noise[bands];
        spectrum(read,-16,noise);
        constexpr int starts[]={-4,1,7,14};
        float sum=0, background=0;
        for(int i=0;i<4;++i) {
            auto row=p.power[i];
            spectrum(read,starts[i],row);
            for(int j=0;j<bands;++j) {
                // Suppress persistent room tones and sub-bass. Avoid fitting
                // noise in the decay by using the same pre-impact reference.
                float weight=(j==0 ? .025f : j==1 ? .65f : j<5 ? 1.6f : 1.f);
                float width=float(bins[j+1]-bins[j]);
                if (!i) background+=noise[j]*weight*width;
                row[j]=std::max(0.f,row[j]-1.25f*noise[j])*weight;
                if (!i) sum+=row[j]*width;
            }
        }
        if (!(sum>3.f*background && sum>1.e-6f) || !std::isfinite(sum)) return false;
        for(auto &row:p.power) for(float &v:row) v=std::min(v/sum,1.f);
        return true;
    }
    void synthesize(float *pcm, const Profile &a, const Profile &b,
                    const Profile &c, bool release) {
        // Blend three mature observations, then excite their resonances with
        // new random phases. No microphone sample is available on this path.
        std::fill_n(pcm,length,0.f);
        float mix=.51f+.25f*draw();
        float pitch=(.955f+.09f*draw())*(release ? 1.08f : 1.f);
        float decay=(.85f+.32f*draw())*(release ? .70f : 1.f);
        float tilt=(draw()-.5f)*.40f+(release ? .05f : -.10f);
        float peak=0;
        for(int frame=0;frame<9;++frame) {
            int row=std::min(frame,3);
            Complex x[n]{};
            int band=0;
            for(int k=1;k<half;++k) {
                // Nearest FFT bin avoids a one-bin jump on small pitch changes.
                float bin=k/pitch+.5f;
                while(band<bands && bin>=bins[band+1]) ++band;
                if (band==bands) break;
                float power=mix*a.power[row][band]+(1.f-mix)*.5f*
                            (b.power[row][band]+c.power[row][band]);
                // Preserve a little of the initial resonance in the ring-out.
                if(frame>=3)
                    power=.86f*power+.14f*(mix*a.power[1][band]+(1.f-mix)*.5f*
                                         (b.power[1][band]+c.power[1][band]));
                float mag=std::sqrt(power)*(.60f+.75f*draw())*
                          (1.f+tilt*std::min(1.f,bin/48.f));
                auto phase=roots[int(draw()*half)];
                if(draw()<.5f) mag=-mag;
                x[k]={mag*phase.re,mag*phase.im};
                x[n-k]={x[k].re,-x[k].im};
            }
            transform(x);
            float tail=std::exp(-.36f*std::max(0,frame-3)/decay);
            for(int i=0;i<n;++i) {
                int pos=frame*half+i;
                float envelope=-roots[i/2].im;
                if(!frame) {
                    // Brief contact before the body rings out.
                    float onset=std::clamp((i-148)/56.f,0.f,1.f);
                    envelope*=onset*(1.f+.40f*std::max(0.f,1.f-std::abs(i-212)/64.f));
                }
                pcm[pos]+=x[i].re*(tail*envelope);
                peak=std::max(peak,std::abs(pcm[pos]));
            }
        }
        // A short damped case resonance gives the strike some weight.
        // Only excite it when the keyboard has low-mid energy.
        float weight=0, moment=0;
        for(int j=1;j<=4;++j) {
            float w=mix*a.power[0][j]+(1.f-mix)*.5f*(b.power[0][j]+c.power[0][j]);
            weight+=w;
            moment+=w*(j+1);
        }
        if (weight>.001f) {
            float hz=93.75f*pitch*moment/weight;
            float step=6.283185307f*hz/48000.f;
            float gain=peak*std::min(.30f,.94f*std::sqrt(weight))*(release ? .60f : 1.f);
            float fall=std::exp(-1.f/(680.f*decay));
            float coeff=2.f*std::cos(step)*fall, square=fall*fall;
            float prev=-gain*std::sin(step), y=0;
            for(int i=168;i<length;++i) {
                float next=coeff*y-square*prev;
                pcm[i]+=y*std::min(1.f,(length-1-i)/360.f);
                peak=std::max(peak,std::abs(pcm[i]));
                prev=y;
                y=next;
            }
        }
        float scale=1.f/std::max(peak,1.e-6f);
        for(int i=0;i<length;++i) pcm[i]*=scale;
    }
};
} // namespace typing::timbre
