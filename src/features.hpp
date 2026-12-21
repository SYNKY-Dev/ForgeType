// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace typing {
// The training extractor and filter use this same causal frontend. A row
// describes a group of impacts, not a key identity. No waveform history.
class Activity {
    struct Band {
        float power = 0, edge = 0, top = 0, high = 0, mid = 0;
    };
    static constexpr int width = 10;
    struct Impact {
        float x[width]{};
        int age = 1000;
    };
    struct Channel {
        Band h[50]{};
        float last = 0, diff = 0;
        void push(const float *p) {
            std::memmove(h, h+10, 40*sizeof(Band));
            for (int t = 40; t < 50; ++t, p += 48) {
                Band f;
                float a = 0, b = 0;
                for (int i = 0; i < 48; ++i) {
                    float x = p[i], d = x - last;
                    f.power += x*x;
                    f.edge += d*d;
                    f.top += (d-diff)*(d-diff);
                    last = x;
                    diff = d;
                    // Contrasts of adjacent averages give two broad bands.
                    a += x;
                    b += x;
                    if (i >= 4) a -= 2*p[i-4];
                    if (i >= 8) a += p[i-8];
                    if (i >= 10) b -= 2*p[i-10];
                    if (i >= 20) b += p[i-20];
                    if (i >= 7) f.high += a*a / (41*16.f);
                    if (i >= 19) f.mid += b*b / (29*100.f);
                }
                f.power /= 48.f;
                f.edge /= 48.f;
                f.top /= 48.f;
                h[t] = f;
            }
        }

        static float ratio(float a, float b) {
            return std::log(std::clamp((a+1e-11f)/(b+1e-11f), .0001f, 10000.f));
        }
        bool measure(int t, Impact &hit, float edgeFloor) const {
            float peak = h[t].edge;
            if (peak < edgeFloor) return false;
            for (int j=-5; j<=6; ++j) if (h[t+j].edge > peak) return false;
            float before = 0, tail = 0, body = 0, early = 0, late = 0;
            for (int j=5; j<=15; ++j) {
                before += h[t-j].edge;
                tail += h[t+j].edge;
                early += h[t-j].high;
                late += h[t+j].high;
            }
            before /= 11;
            tail /= 11;
            if (peak < before*4.f || peak < tail*2.8f) return false;
            Band sum;
            for (int j=-2; j<=3; ++j) {
                const auto &f = h[t+j];
                sum.power += f.power;
                sum.edge += f.edge;
                sum.top += f.top;
                sum.high += f.high;
                sum.mid += f.mid;
                if (j>0) body += f.edge;
            }
            hit = {{std::log(peak), ratio(before,peak), ratio(tail,peak),
                    ratio(body/3,peak), ratio(sum.high,sum.mid),
                    ratio(sum.high,sum.edge), ratio(sum.top,sum.edge),
                    ratio(sum.edge,sum.power), ratio(late/11,sum.high/6),
                    ratio(early/11,sum.high/6)}, 0};
            return true;
        }
    } channel[2];
    Impact recent[12]{};
public:
    bool impact = false, sharp = false;
    using Row = std::array<float, 2*width+3>;
    // Each call consumes exactly 10 ms at 48 kHz. The 20 ms lookahead
    // is already present in RNNoise. Merge coincident L/R impulses.
    bool feed(const float *const *input, int channels, Row &row, float edgeFloor=4.e-7f) {
        for (int c=0; c<channels; ++c) channel[c].push(input[c]);
        impact = sharp = false;
        for (int t=20; t<30; ++t) {
            for (auto &h : recent) if (h.age < 1000) ++h.age;
            if (recent[0].age < 55) continue;
            Impact best;
            for (int c=0; c<channels; ++c) {
                Impact candidate;
                if (channel[c].measure(t, candidate, edgeFloor) &&
                    (best.age || candidate.x[0]>best.x[0])) best = candidate;
            }
            if (best.age) continue;
            std::memmove(recent+1, recent, 11*sizeof(Impact));
            recent[0] = best;
            impact = true;
            const auto &x = best.x;
            sharp = x[1] < -2.3f && x[2] > -5.6f && x[4] > -1.f && x[7] > -5.2f;
        }
        if (!impact || recent[2].age > 640) return false;
        int n = 3;
        while (n < 12 && recent[n].age <= 640) ++n;
        for (int k=0; k<width; ++k) {
            float mean = 0, variance = 0;
            for (int j=0; j<n; ++j) mean += recent[j].x[k]/n;
            for (int j=0; j<n; ++j) {
                float d = recent[j].x[k] - mean;
                variance += d*d;
            }
            row[k] = mean;
            row[k+width] = std::sqrt(variance/n);
        }
        float gap = float(recent[n-1].age-recent[0].age)/(n-1), spread = 0;
        for (int j=1; j<n; ++j) {
            float d = recent[j].age-recent[j-1].age-gap;
            spread += d*d;
        }
        row[20] = float(n);
        row[21] = gap;
        row[22] = std::sqrt(spread/(n-1));
        return true;
    }
};
} // namespace typing
