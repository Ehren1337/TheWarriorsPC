// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The voice processor's per-channel filter, a state variable filter. DLS2 (DSFILTERDESC mode 1) is its low
// pass: cutoff 0 with resonance 0x8000 passes the sound unchanged. The parametric equalizer (mode 2) adds its
// band pass, scaled to unit gain at the centre, times G - 1 to the input, so a gain of 0x4000 changes nothing.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace temp_recomp {

class AudioVoiceFilter {
public:
    // cutoff: signed, 4096 steps an octave below the fully open filter. resonance: damping, 0x8000 none at all
    void Configure(unsigned channel, uint16_t cutoff, uint16_t resonance) noexcept {
        cutoff_[channel] = Frequency(cutoff);
        damping_[channel] = std::clamp(float(resonance) / 32768.0f, 0.079407f, 1.0f);
        boost_[channel] = 0;
        equalizer_[channel] = false;
    }
    // frequency: the DLS2 cutoff's scale (titles compute both with the same helper). gain: signed 2.14 at the
    // centre. q: the 3-bit Q field; damping 2^(-q/2), Q 1 to about 11, is a reading: no title showed more than 0.
    void ConfigureEqualizer(unsigned channel, uint16_t frequency, uint16_t gain, uint32_t q) noexcept {
        cutoff_[channel] = Frequency(frequency);
        damping_[channel] = std::exp2(-float(q & 7) / 2);
        boost_[channel] = (float(int16_t(gain)) / 16384.0f - 1.0f) * damping_[channel];
        equalizer_[channel] = true;
    }
    void Bypass() noexcept {
        for (unsigned channel = 0; channel < 2; ++channel) Configure(channel, 0, 0x8000);
        Reset();
    }
    void Reset() noexcept { low_[0] = low_[1] = band_[0] = band_[1] = 0; }
    bool Audible() const noexcept {
        for (unsigned channel = 0; channel < 2; ++channel)
            if (equalizer_[channel] ? boost_[channel] != 0 : cutoff_[channel] != 1 || damping_[channel] != 1) return true;
        return false;
    }
    float Run(unsigned channel, float sample) noexcept {
        band_[channel] += cutoff_[channel] * (sample - low_[channel] - damping_[channel] * band_[channel]);
        low_[channel] = std::clamp(low_[channel] + cutoff_[channel] * band_[channel], -1.0f, 1.0f);
        if (!equalizer_[channel]) return low_[channel];
        return std::clamp(sample + boost_[channel] * band_[channel], -1.0f, 1.0f);
    }

private:
    static float Frequency(uint16_t word) noexcept {
        return std::clamp(std::exp2(float(int16_t(word)) / 4096.0f), 1.0f / 256, 1.0f);
    }

    float cutoff_[2]{1, 1}, damping_[2]{1, 1}, boost_[2]{}, low_[2]{}, band_[2]{};
    bool equalizer_[2]{};
};

}  // namespace temp_recomp
