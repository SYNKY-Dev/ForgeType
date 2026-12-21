// SPDX-License-Identifier: MIT
// Adapted from KeyVeil fb7563f. Copyright (c) 2026 KeyVeil contributors.
// Preserve the detector, recorded contacts, resonances and timbre analysis.
// The host owns timing, attenuation, channel routing and the AI decision.
#include "KeyVeil.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <random>

namespace keyveil {
bool validTone(unsigned code) noexcept {
    return code >= 100000 && code <= 999999 && (code / 100) % 100 >= 10 && code % 100 >= 10;
}

namespace {
#include "Mechanical.inc"

constexpr unsigned maxChannels = 8;
constexpr unsigned maxDelay = 1152; // 6 ms at 192 kHz
constexpr float pi = 3.14159265359f;
constexpr unsigned context = 8;
constexpr std::array<float, 7> centers{560, 840, 1260, 1890, 2835, 4250, 6375};

float unit(float x) noexcept {
    return std::isfinite(x) ? std::clamp(x, 0.f, 1.f) : 0.f;
}

// Entropy collection only on construction. The audio path uses a local
// non-cryptographic PRNG for synthesis, with a reproducible option for tests.
std::uint64_t initialSeed() noexcept {
    try {
        std::random_device source;
        return (std::uint64_t(source()) << 32) | source();
    } catch (...) {
        return std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    }
}

struct Random {
    std::uint64_t state;
    std::uint32_t next() noexcept {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return std::uint32_t((z ^ (z >> 31)) >> 32);
    }
    float range(float low, float high) noexcept {
        return low + (high - low) * (float(next() >> 8) / 16777216.f);
    }
};

// Bilinear one-pole high pass. Cascades produce successively narrower bands.
struct HighPass {
    float memory = 0;
    float step(float x, float coefficient) noexcept {
        const float y = coefficient * (x - memory);
        memory = x - y + (1.f - coefficient) * (x - memory);
        if (std::abs(memory) < 1.e-20f) memory = 0;
        return y;
    }
};

struct Window {
    float mid = 0, high = 0, peak = 0;
};

struct Detector {
    struct Bands { HighPass a, b, c; };
    Bands bands[maxChannels]{};
    Window bins[maxChannels]{}, history[context]{};
    unsigned samples = 0, oldest = 0;
    float recent = 0, background = 0, recentMid = 0, midBase = 0;
    float crest = 0, previous = 0;

    void feed(unsigned channel, float x, float lower, float upper) noexcept {
        auto& f = bands[channel];
        const float mid = f.a.step(x, lower);
        const float high = f.c.step(f.b.step(mid, upper), upper);
        auto& bin = bins[channel];
        bin.mid += mid * mid;
        bin.high += high * high;
        bin.peak = std::max(bin.peak, std::abs(mid));
    }

    // Score the oldest half-millisecond window using only *earlier* energy
    // for the baseline, plus 3.5 ms of future context to check for decay.
    float score(unsigned channels, float threshold, float sensitivity,
                bool allowSoft = false) noexcept {
        // Use a single channel's complete feature vector. Empty surround
        // planes must not dilute the attack of a microphone on one plane.
        Window bin{};
        for (unsigned c = 0; c < channels; ++c) {
            if (bins[c].high > bin.high) bin = bins[c];
            bins[c] = {};
        }
        const float norm = 1.f / float(samples);
        // Fewer samples per window make sustained noise appear more impulsive.
        const float variance = std::clamp((20.f - float(samples)) * .03f, 0.f, .36f);
        samples = 0;
        bin.mid *= norm;
        bin.high *= norm;
        history[oldest] = bin;
        oldest = (oldest + 1) % context;
        const Window& onset = history[oldest];
        const float sustained = recentMid;
        midBase += .014f * (onset.mid - midBase);
        if (midBase < 1.e-20f) midBase = 0;
        recentMid += .21f * (onset.mid - recentMid);
        if (recentMid < 1.e-20f) recentMid = 0;
        // A decaying peak rejects periodic impulses from voiced harmonics.
        const float gate = threshold + std::max((4.f - 1.65f * sensitivity) * crest, std::max(
            (11.f - 7.f * sensitivity) * background,
            (6.f - 3.5f * sensitivity) * recent));
        crest = std::max(previous, .962f * crest);
        previous = onset.high;
        if (crest < 1.e-20f) crest = 0;
        recent += .21f * (onset.high - recent);
        background += (onset.high > background ? .014f : .032f) * (onset.high - background);
        if (recent < 1.e-20f) recent = 0;
        if (background < 1.e-20f) background = 0;
        if (onset.high < .40f * gate) return 0;

        float mids = 0, early = 0, tail = 0, peak = 0;
        Window loudest{};
        for (unsigned i = 0; i < 3; ++i) {
            const auto& w = history[(oldest + i) % context];
            if (w.high > loudest.high) loudest = w;
            mids += w.mid;
            early += w.high;
            peak = std::max(peak, w.peak);
            tail += history[(oldest + i + 5) % context].high;
        }
        // Consonants can be sharp, but often cluster near one end of the
        // spectrum. Require a more pronounced attack for these candidates.
        const bool broadband = early >= .33f * mids && early <= .68f * mids;
        const bool tonal = background < .09f * midBase;
        const float contrast = broadband && !tonal ? 1.3f : 3.35f;
        // Allow more mid-band energy when a steady low tone is already present.
        const float newMid = std::max(.24f * mids, mids - 2.85f * sustained);
        if (loudest.high < gate * contrast ||
            (!allowSoft && background > .04f * midBase &&
                early < (.33f - .155f * sensitivity) * newMid) ||
            early < (allowSoft ? .04f : (.115f - .065f * sensitivity)) *
                std::max(.38f * mids, mids - 2.64f * sustained) ||
            early < (1.9f + variance - .75f * sensitivity) * tail ||
            loudest.high * 3.f < (2.9f + 1.6f * variance - .95f * sensitivity) * tail)
            return 0;
        return std::min(peak, 4.6f * std::sqrt(loudest.high));
    }
};

// A bank of overlapping constant-Q passbands measures the broad resonance
// of a contact, even when its first millisecond is dominated by scrape noise.
struct Resonator {
    float gain = 0, feedback = 0, damping = 0;
    struct State { float first = 0, second = 0; };
    State states[maxChannels]{};
    void prepare(float rate, float hz) noexcept {
        const float w = 2.f * pi * hz / rate;
        const float alpha = std::sin(w) / 5.f; // Q = 2.5
        gain = alpha / (1.f + alpha);
        feedback = 2.f * std::cos(w) / (1.f + alpha);
        damping = (1.f - alpha) / (1.f + alpha);
    }
    float step(unsigned c, float x) noexcept {
        auto& s = states[c];
        const float v = x * gain;
        const float y = v + s.first;
        s.first = feedback * y + s.second;
        s.second = -v - damping * y;
        if (std::abs(s.first) + std::abs(s.second) < 1.e-20f) s = {};
        return y;
    }
};

struct Energy {
    std::array<float, centers.size()> bands{};
    float mid = 0, high = 0;
    void add(const Energy& e) noexcept {
        mid += e.mid;
        high += e.high;
        for (unsigned j = 0; j < bands.size(); ++j) bands[j] += e.bands[j];
    }
};

struct Tone {
    float pitch = 0, brightness = 0, duration = 0;
    explicit Tone(unsigned code) noexcept {
        pitch = (float(code / 10000) - 10.f) / 89.f;
        brightness = (float((code / 100) % 100) - 10.f) / 89.f;
        duration = (float(code % 100) - 10.f) / 89.f;
    }
};

// Each damped mode rings at a different frequency, decay and stereo position.
// Coefficients are computed only at event boundaries.
struct Mode {
    float a, b, x, y, pan, drive;
    void start(float rate, float hz, float decayMs, float gain, Random& rng) noexcept {
        const float r = std::exp(-1000.f / (rate * decayMs));
        const float w = (2.f * pi / rate) * std::min(hz, .45f * rate);
        const float phase = rng.range(-.45f, .45f);
        a = 2.f * r * std::cos(w);
        b = -r * r;
        // Scale a two-sample noise difference to give the same excitation
        // power at every rate and bandwidth, including short release modes.
        drive = gain * std::sqrt(.5f * (1.f + b));
        x = gain * std::sin(phase);
        y = gain * std::sin(phase - w) / r;
        pan = rng.range(-.22f, .22f);
    }
    float step(float roughness) noexcept {
        const float z = a * x + b * y + drive * roughness;
        y = x;
        return x = z;
    }
};

struct Accent {
    float pitch = 0; // zero lets an isolated tap choose its own pitch
    bool wide = false;
};

struct Event {
    unsigned wait = 0;
    float level = 0;
    bool hard = false, release = false;
    unsigned code = 0;
    Accent accent{};
};

// Blend a short, publicly recorded switch impact with a lighter click.
// The fixed bank is read directly. No microphone samples enter this layer.
struct Contact {
    unsigned index = 0, click = 0;
    float position = 0, step = 0, gain = 0, blue = 0, fall = 0;
    float memory = 0, cutoff = 0;
    static constexpr int radius = mechanical::padding - 1;
    float kernel[radius + 1]{};

    void prepareLowPass() noexcept {
        // For decimation only. A symmetric 23-tap windowed sinc reads the
        // already available bank data, adding no delay to the live signal.
        const float edge = 1.f / step - .105f;
        float sum = kernel[0] = edge;
        for (int k = 1; k <= radius; ++k) {
            const float x = pi * static_cast<float>(k);
            kernel[k] = std::sin(edge * x) / x * (.54f + .46f * std::cos(x / radius));
            sum += 2.f * kernel[k];
        }
        for (auto& weight : kernel) weight /= sum;
    }

    unsigned start(float rate, const Event& event, float pitch, float brightness,
                   const Tone& custom, Random& rng) noexcept {
        index = event.release ? mechanical::attacks + rng.next() % mechanical::returns
                              : rng.next() % mechanical::attacks;
        click = mechanical::attacks + mechanical::returns + unsigned(event.release);
        position = memory = 0;
        // Correlated pitch changes keep the plate sound recognizable from tap to tap.
        const float tuning = event.code ? .72f + .56f * custom.pitch : (event.hard ? 1.02f : .95f);
        const float speed = std::clamp(tuning * (.5f + .5f * pitch) *
            (event.accent.wide ? .88f : 1.f), .63f, 1.38f);
        step = mechanical::rate * speed / rate;
        if (step > 1.f) prepareLowPass();
        gain = event.level * (event.release ? .76f : .88f);
        blue = brightness * rng.range(.12f, .34f);
        const float hz = event.code ? 1450.f + 9500.f * brightness
                                    : (event.hard ? 10300.f : 4900.f);
        cutoff = 1.f - std::exp(-2.f * pi * hz / rate);
        fall = std::exp(-(event.code ? 86.f * (1.f - custom.duration) : 5.f) / rate);
        return static_cast<unsigned>(std::ceil(mechanical::frames / step));
    }

    float read(unsigned row, unsigned at, float t) const noexcept {
        const auto* x = mechanical::samples[row] + mechanical::padding + at;
        if (step > 1.f) {
            float p = kernel[0] * x[0], q = kernel[0] * x[1];
            for (int k = 1; k <= radius; ++k) {
                p += kernel[k] * (x[-k] + x[k]);
                q += kernel[k] * (x[1-k] + x[1+k]);
            }
            return p + t * (q - p);
        }
        const float a = x[-1], b = x[0], c = x[1], d = x[2];
        return b + .5f * t * (c - a + t * (2.f * a - 5.f * b + 4.f * c - d +
               t * (3.f * (b - c) + d - a)));
    }

    float next() noexcept {
        if (position >= mechanical::frames) return 0;
        const auto at = static_cast<unsigned>(position);
        const float t = position - static_cast<float>(at);
        float impact = read(index, at, t);
        if (blue > 0) impact += blue * read(click, at, t);
        memory += cutoff * (impact - memory);
        position += step;
        gain *= fall;
        return memory * gain / 32768.f;
    }
};

struct Voice {
    Mode modes[5]{};
    Contact contact{};
    unsigned remaining = 0, textureFrames = 0;
    float pan[maxChannels]{}, texture[maxChannels]{};
    float grain1 = 0, grain2 = 0, friction = 0, fade = 0;
    float noise = 0, decay = 0, color = 0, strike = 0, rise = 0;

    void start(float rate, unsigned channels, const Event& event, Random& rng) noexcept {
        const auto& [wait, level, hard, release, code, accent] = event;
        const Tone custom(code);
        const float colorMix = code ? custom.brightness : (hard ? 1.f : 0.f);
        const float base = accent.pitch ? accent.pitch * rng.range(.965f, 1.035f) : rng.range(.94f, 1.06f);
        const float pitch = base * (release ? 1.12f : 1.f);
        const float length = rng.range(.77f, 1.22f) * (release ? .72f : 1.f) *
            (code ? .52f + 1.46f * custom.duration : 1.f) * (accent.wide ? 1.22f : 1.f);
        const float tone = code ? .53f + .88f * custom.pitch : (hard ? 1.f : .71f);
        auto excite = [&](int index, float low, float high, float time, float gain) {
            // Preserve a recognizable cluster of resonances on repeated taps.
            const float spread = accent.pitch ? .16f : .5f;
            const float hz = .5f * (low + high) + (high - low) * rng.range(-spread, spread);
            modes[index].start(rate, hz * pitch * tone,
                time * length * rng.range(.75f, 1.2f),
                gain * level * rng.range(.65f, 1.23f), rng);
        };
        excite(0, 440, 810, 1.85f, accent.wide ? .41f : .24f - .11f * colorMix);
        excite(1, 940, 1480, 1.38f, release ? .20f : .31f);
        excite(2, 1950, 3050, .79f, .25f);
        excite(3, 3300, 4740, .62f, .12f + .11f * colorMix);
        excite(4, 5260, 7130, .46f, .07f + .12f * colorMix);
        grain1 = grain2 = 0;
        friction = .88f;
        fade = std::exp(-1000.f / (rate * length * (release ? 5.8f : 9.2f)));
        textureFrames = unsigned(rate * length * .042f);
        remaining = std::max(textureFrames, contact.start(rate, event, pitch, colorMix, custom, rng));
        noise = level * (code ? .19f + .40f * colorMix : (hard ? .46f : .30f));
        decay = std::exp(-1000.f / (rate * length * rng.range(1.25f, 3.2f)));
        const float cutoff = code ? 2300.f + 9100.f * colorMix : (hard ? 8100.f : 4300.f);
        color = 1.f - std::exp(-2.f * pi * cutoff / rate);
        strike = 1.f;
        rise = std::exp(-1000.f / (rate * (.16f - .105f * colorMix)));
        for (unsigned c = 0; c < channels; ++c) {
            texture[c] = 0;
            pan[c] = rng.range(-1.f, 1.f) * (accent.wide ? 1.5f : 1.f);
        }
    }

    void add(float* out, unsigned channels, Random& rng) noexcept {
        --remaining;
        const float impact = contact.next();
        if (!textureFrames) {
            for (unsigned c = 0; c < channels; ++c)
                out[c] += impact * (1.f + .07f * pan[c]);
            return;
        }
        --textureFrames;
        const float common = rng.range(-.84f, .84f);
        const float scrape = common * friction;
        const float roughness = scrape - grain2;
        grain2 = grain1;
        grain1 = scrape;
        friction *= fade;
        float body = 0, side = 0;
        for (auto& m : modes) {
            const float z = m.step(roughness);
            body += z;
            side += z * m.pan;
        }
        strike *= rise;
        if (strike < 1.e-10f) strike = 0;
        for (unsigned c = 0; c < channels; ++c) {
            const float grain = common + rng.range(-.41f, .41f);
            texture[c] += color * (grain - texture[c]);
            const float detail = body + side * pan[c] + texture[c] * noise;
            out[c] += (impact * (1.f + .07f * pan[c]) + .035f * detail) * (1.f - strike);
        }
        noise *= decay;
    }
};

} // namespace

struct Calibrator::Impl {
    float rate;
    unsigned hop;
    float lower, upper;
    Detector detector{};
    std::array<Resonator, centers.size()> filters{};
    std::array<Energy, context> history{};
    Energy attack{}, body{}, tail{};
    unsigned elapsed = 0, cooldown = 0, accepted = 0;
    double pitch = 0, brightness = 0, duration = 0;

    explicit Impl(unsigned sampleRate)
        : rate(float(std::clamp(sampleRate, 16000u, 192000u))),
          hop(unsigned(.0005f * rate + .5f)),
          lower(1.f / (1.f + std::tan(pi * 700.f / rate))),
          upper(1.f / (1.f + std::tan(pi * 2200.f / rate))) {
        for (unsigned j = 0; j < filters.size(); ++j) filters[j].prepare(rate, centers[j]);
    }

    void summarize() noexcept {
        // Reject sustained vowels, frication and strong overlapping sounds.
        // Attack, body, tail span 2, 6 and 8 ms respectively.
        if (attack.high < 1.e-7f || attack.mid < 1.e-7f ||
            body.high > 1.9f * attack.high || tail.high > .55f * attack.high ||
            tail.mid > 1.45f * attack.mid || accepted >= 65535) return;
        float weighted = 0, total = 0;
        for (unsigned j = 0; j < centers.size(); ++j) {
            // Reduce the bias towards wider, higher bands.
            const float power = (.35f * attack.bands[j] + body.bands[j]) /
                std::sqrt(centers[j]);
            weighted += power * float(j);
            total += power;
        }
        if (total < 1.e-12f) return;
        ++accepted;
        pitch += unit((weighted / total - .6f) / 4.6f);
        brightness += unit((attack.high / attack.mid - .055f) / .75f);
        duration += unit(std::sqrt(std::sqrt(tail.mid / (4.f * attack.mid))) * 1.4f);
    }

    void score(unsigned channels) noexcept {
        const auto slot = detector.oldest;
        const float hit = detector.score(channels, 2.e-7f, .64f, true);
        auto& current = history[slot];
        current.mid = detector.history[slot].mid;
        current.high = detector.history[slot].high;
        if (cooldown) --cooldown;
        if (hit && !cooldown) {
            cooldown = 100;
            attack = body = tail = {};
            for (unsigned i = 0; i < context; ++i)
                (i < 4 ? attack : body).add(history[(detector.oldest + i) % context]);
            elapsed = context;
        } else if (elapsed) {
            (elapsed < 16 ? body : tail).add(current);
            if (++elapsed == 32) {
                summarize();
                elapsed = 0;
            }
        }
        history[detector.oldest] = {};
    }

    void process(const float* const* data, unsigned channels, unsigned frames) noexcept {
        if (!data || !channels || channels > maxChannels) return;
        for (unsigned c = 0; c < channels; ++c) if (!data[c]) return;
        for (unsigned i = 0; i < frames; ++i) {
            auto& sums = history[detector.oldest].bands;
            for (unsigned c = 0; c < channels; ++c) {
                const float raw = data[c][i];
                const float x = std::isfinite(raw) ? std::clamp(raw, -8.f, 8.f) : 0.f;
                detector.feed(c, x, lower, upper);
                for (unsigned j = 0; j < filters.size(); ++j) {
                    const float y = filters[j].step(c, x);
                    sums[j] += y * y;
                }
            }
            if (++detector.samples == hop) score(channels);
        }
    }
};

Calibrator::Calibrator(unsigned rate) : impl_(std::make_unique<Impl>(rate)) {}
Calibrator::~Calibrator() = default;
void Calibrator::process(const float* const* data, unsigned channels, unsigned frames) noexcept {
    impl_->process(data, channels, frames);
}
unsigned Calibrator::count() const noexcept { return impl_->accepted; }
unsigned Calibrator::toneCode() const noexcept {
    if (count() < 6) return 0;
    const auto field = [this](double total) { return 10u + unsigned(total * 89 / count() + .5); };
    return 10000u * field(impl_->pitch) + 100u * field(impl_->brightness) + field(impl_->duration);
}

void Calibrator::reset() noexcept {
    *impl_ = Impl(unsigned(impl_->rate));
}

struct Acoustics::Impl {
    Random rng;
    Detector detector{};
    Voice voices[12]{};
    unsigned release = 0, cooldown = 0, cursor = 0;
    Event pending{};
    float envelope[50]{};
    const float lower = 1.f / (1.f + std::tan(pi * 700.f / 48000.f));
    const float upper = 1.f / (1.f + std::tan(pi * 2200.f / 48000.f));
    const float threshold = 4.e-5f * std::exp(-8.5f * .58f);
    explicit Impl(std::uint64_t seed) : rng{seed ? seed : initialSeed()} {}
    void play(Event e) noexcept {
        Voice* slot = voices;
        for (auto& v : voices) if (v.remaining < slot->remaining) slot = &v;
        slot->start(48000.f, 1, e, rng);
    }
};

Acoustics::Acoustics(std::uint64_t seed) : impl_(std::make_unique<Impl>(seed)) {}
Acoustics::~Acoustics() = default;
void Acoustics::clearVoices() noexcept {
    impl_->release = 0;
    for (auto& v : impl_->voices) v.remaining = 0;
}
void Acoustics::reset() noexcept {
    auto& a = *impl_;
    a.detector = {};
    a.cooldown = a.cursor = 0;
    std::fill_n(a.envelope, 50, 0.f);
    clearVoices();
}

// For each 10 ms input block, return gains aligned to the 20 ms older
// RNNoise output. Retain only energies and the attenuation schedule.
void Acoustics::measure(const float* const* data, unsigned channels, float gain[10]) noexcept {
    auto& a = *impl_;
    for (unsigned ms = 0; ms < 10; ++ms) {
        for (unsigned i = ms*48; i < (ms+1)*48; ++i) {
            for (unsigned c = 0; c < channels; ++c)
                a.detector.feed(c, data[c][i], a.lower, a.upper);
            if (++a.detector.samples < 24) continue;
            float peak = a.detector.score(channels, a.threshold, .58f);
            if (a.cooldown) --a.cooldown;
            if (peak > 0 && !a.cooldown) {
                a.cooldown = 44;
                // The measured onset was about 4 ms ago. Leave most of
                // the low voice band intact even on false positives.
                for (unsigned j=0; j<13; ++j) {
                    auto& cut = a.envelope[(a.cursor+45+j)%50];
                    cut = std::max(cut, j<6 ? .56f : .07f*(13-j));
                }
            }
        }
        auto& cut = a.envelope[(a.cursor+30)%50];
        gain[ms] = 1.f-cut;
        cut = 0;
        a.cursor = (a.cursor+1)%50;
    }
}

float Acoustics::next(unsigned strikes, unsigned profile, unsigned code) noexcept {
    auto& a = *impl_;
    if (a.release && !--a.release) a.play(a.pending);
    for (unsigned i=0;i<strikes;++i) {
        if (!validTone(code)) code = 0;
        const bool hard = code || profile==1 || (profile!=2 && a.rng.next()%2);
        float volume = a.rng.range(.72f, 1.04f);
        a.play({0,volume,hard,false,code,{}});
        a.pending = {0,volume*a.rng.range(.29f,.59f),hard,true,code,{}};
        a.release = unsigned(a.rng.range(1800.f,4000.f));
    }
    float result = 0;
    for (auto& v : a.voices)
        if (v.remaining) v.add(&result,1,a.rng);
    return std::clamp(result,-1.f,1.f);
}
} // namespace keyveil
