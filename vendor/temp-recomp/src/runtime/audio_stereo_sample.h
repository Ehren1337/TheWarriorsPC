#pragma once

#include <cstdint>
#include <cstring>

namespace temp_recomp {

struct StereoSample {
    float left;
    float right;
};

inline StereoSample ReadDecodedStereoFrame(const int16_t* samples, uint32_t right_index) {
    return {samples[0] / 32768.0f, samples[right_index] / 32768.0f};
}

inline StereoSample ReadPcmStereoFrame(const uint8_t* bytes, uint32_t bits, uint32_t right_index) {
    if (bits == 8)
        return {(bytes[0] - 128) / 128.0f, (bytes[right_index] - 128) / 128.0f};
    int16_t samples[2];
    std::memcpy(&samples[0], bytes, sizeof(samples[0]));
    std::memcpy(&samples[1], bytes + right_index * sizeof(samples[1]), sizeof(samples[1]));
    return ReadDecodedStereoFrame(samples, 1);
}

} // namespace temp_recomp
