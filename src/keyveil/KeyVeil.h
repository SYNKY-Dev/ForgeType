// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <memory>

namespace keyveil {
// Adapted from KeyVeil fb7563f. Copyright (c) 2026 KeyVeil contributors.
// Three two-digit fields (10..99) for pitch, brightness and decay.
bool validTone(unsigned code) noexcept;
// Feed an optional isolated keyboard sample on a single thread. This analyzer
// only keeps filter states and aggregate statistics, no recording or replay.
class Calibrator {
public:
    explicit Calibrator(unsigned rate);
    ~Calibrator();
    void reset() noexcept;
    Calibrator(const Calibrator&) = delete;
    Calibrator& operator=(const Calibrator&) = delete;
    void process(const float* const* data, unsigned channels, unsigned frames) noexcept;
    unsigned count() const noexcept;
    unsigned toneCode() const noexcept; // 0 until enough credible contacts
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// Host supplies the strike count per sample. Measurement never triggers playback.
class Acoustics {
public:
    explicit Acoustics(std::uint64_t seed);
    ~Acoustics();
    void reset() noexcept;
    void clearVoices() noexcept;
    void measure(const float* const* data, unsigned channels, float gain[10]) noexcept;
    float next(unsigned strikes, unsigned profile, unsigned code) noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
