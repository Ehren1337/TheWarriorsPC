/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Voice parameters and mixing math adapted from the bundled DirectSound runtime.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace temp_recomp {

// Values are owned by the voice. The mixer never borrows the caller's record.
struct CalculatedVoiceData {
    std::array<uint32_t,14> words{};
    std::array<uint32_t,2> hrtf_target{};
    bool eligible=false,updated=false,hrtf_uploaded=false;

    void Apply(std::span<const uint32_t,14> source) {
        const uint32_t dirty=source[0]&0xff;
        if(eligible&&dirty) {
            constexpr unsigned begin[]={1,2,3,5,7,9,10,12};
            constexpr unsigned count[]={1,1,2,2,2,1,2,2};
            for(unsigned group=0;group<8;++group)if(dirty&(1u<<group))
                for(unsigned i=0;i<count[group];++i)words[begin[group]+i]=source[begin[group]+i];
            // The original driver commits and clears its dirty word before
            // returning. The source is never written by this operation.
            words[0]=0;updated=true;
        }
        if(dirty&0x40) {
            const std::span<const uint32_t,14> data=eligible?std::span<const uint32_t,14>(words):source;
            hrtf_target={data[10],data[11]};hrtf_uploaded=true;
        }
    }
    static int32_t Signed(uint32_t word) { return std::bit_cast<int32_t>(word); }
    static int32_t ClampMb(uint32_t value) {return std::clamp(Signed(value),-10000,0);}
    int32_t GainMb(unsigned bin) const {
        const int32_t distance_cone=ClampMb(words[1]+words[2]);
        const uint32_t common=uint32_t(distance_cone);
        if(bin==2)return ClampMb(common+words[7]+words[6]+words[3]);
        if(bin==6||bin==7)return ClampMb(common+words[7]+words[5]+words[3]);
        if(bin==8||bin==9)return ClampMb(common+words[7]+words[4]);
        if(bin==10)return ClampMb(common+words[8]);
        return distance_cone;
    }
    uint16_t Attenuation(unsigned bin,int32_t bin_mb,bool use_data,int32_t volume_mb,uint32_t headroom_mb) const {
        uint32_t attenuation=uint32_t(headroom_mb)-uint32_t(volume_mb)-uint32_t(bin_mb);
        if(use_data)attenuation-=uint32_t(GainMb(bin));
        // Preserve the SDK's unsigned arithmetic and 1/64dB quantization.
        return uint16_t(std::min((attenuation<<6)/100,0xfffu));
    }
    int32_t Pitch(int32_t base,bool use_data) const {
        const auto value=uint32_t(base)+(use_data?words[9]:0);
        return std::clamp(Signed(value),-32767,8191);
    }
};

inline float AudioDecibelGain(int32_t hundredths) {
    if (hundredths == 0) return 1.0f;
    return hundredths <= -10000 ? 0.0f : std::pow(10.0f, hundredths / 2000.0f);
}

inline uint16_t AudioLegacyAttenuation(uint32_t headroom, int32_t volume, int32_t bin) {
    const auto negative = std::bit_cast<int32_t>(headroom - uint32_t(volume) - uint32_t(bin));
    return negative <= 0 ? 0 : uint16_t(std::min((uint32_t(negative) << 6) / 100, 0xfffu));
}

inline float AudioAttenuationGain(uint16_t attenuation) {
    if (attenuation == 0) return 1.0f;
    return attenuation == 0xfff ? 0.0f : std::pow(10.0f, -float(attenuation) / (64 * 20));
}

inline int32_t AudioFrequencyPitch(uint32_t hz) {
    if (!hz) throw std::invalid_argument("Invalid native voice playback rate");
    // The ratio is rounded to float before the original log2 conversion.
    const float ratio = float(double(hz) * double(1.0f / 48000.0f));
    return int32_t(std::lrint(4096.0 * std::log2(double(ratio))));
}

inline double AudioPitchStep(int32_t pitch) {
    if (pitch == 0) return 1.0;
    return std::exp2(double(std::clamp(pitch, -32767, 8191)) / 4096.0);
}

// route_bin: the bin a routed voice sends to its owner through, -1 when it is not routed
template<class BinGain>
void AudioSpeakerLevels(uint32_t channels, std::span<const uint8_t> bins, int route_bin,
                        BinGain gain_for, float gains[2][2]) {
    // A hardware voice owns two channels in a contiguous run of slots.
    const uint32_t count = static_cast<uint32_t>(bins.size());
    const auto voices = (std::max(channels, 1u) - 1) / 2 + 1;
    const auto per_voice = std::max(count / voices, 2u);
    const uint32_t step = channels == 1 ? 1 : 2;
    bool speakers = false;
    for (const auto bin : bins) speakers |= bin < 10 && bin != 3;
    for (uint32_t channel = 0; channel < 2; ++channel) {
        gains[channel][0] = gains[channel][1] = 0.0f;
        for (uint32_t slot = channel; channel < channels && slot < per_voice && slot < count; slot += step) {
            const auto bin = bins[slot];
            if (bin == route_bin) continue;
            if (speakers && (bin == 3 || bin > 9)) continue;
            const float gain = gain_for(bin) * (bin == 2 ? 0.707f : 1.0f);
            if (!speakers || bin == 2 || !(bin & 1)) gains[channel][0] = std::max(gains[channel][0], gain);
            if (!speakers || bin == 2 || (bin & 1)) gains[channel][1] = std::max(gains[channel][1], gain);
        }
    }
}

template<class BinGain>
void AudioMixBusLevels(uint32_t channels, std::span<const uint8_t> bins, unsigned route_bin,
                       BinGain gain_for, float gains[2]) {
    const unsigned step = channels == 1 ? 1 : 2;
    for (unsigned channel = 0; channel < std::min(channels, 2u); ++channel)
        for (unsigned slot = channel; slot < bins.size(); slot += step)
            if (bins[slot] == route_bin) gains[channel] += gain_for(route_bin);
}

inline void ApplyAudioSpatialLevels(bool listener_relative, std::span<const float,3> position,
                                    std::span<const float,3> listener, std::span<const float,3> front,
                                    std::span<const float,3> top, float minimum, float maximum,
                                    std::span<const float> curve, float gains[2][2]) {
    float d[3] = {position[0], position[1], position[2]};
    for (int i = 0; i < 3 && !listener_relative; ++i) d[i] -= listener[i];
    const float distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float attenuation = 1;
    if (distance > minimum && curve.empty()) {
        attenuation = minimum / std::min(distance, maximum);
    } else if (distance > minimum && maximum > minimum) {
        const float at = (std::min(distance, maximum) - minimum) / (maximum - minimum) * curve.size();
        const auto i = std::min(std::size_t(at), curve.size() - 1);
        const float from = i ? curve[i - 1] : 1.0f;
        attenuation = from + (curve[i] - from) * (at - i);
    }
    const float right[3] = {top[1] * front[2] - top[2] * front[1],
                            top[2] * front[0] - top[0] * front[2],
                            top[0] * front[1] - top[1] * front[0]};
    const float side = listener_relative ? d[0] : d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
    const float pan = distance > 1e-3f ? side / distance : 0.0f;
    for (int channel = 0; channel < 2; ++channel) {
        gains[channel][0] *= attenuation * std::min(1.0f, 1.0f - pan);
        gains[channel][1] *= attenuation * std::min(1.0f, 1.0f + pan);
    }
}

}  // namespace temp_recomp
