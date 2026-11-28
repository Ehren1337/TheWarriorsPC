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
// Decode storage and sampling adapted from the bundled DirectSound mixer.
#pragma once

#include "audio_stereo_sample.h"
#include "xbox_adpcm.h"

namespace temp_recomp {

// The voice lock serializes decode against guest buffer publication.
struct AudioAdpcmBlock {
    int64_t address = -1;
    int16_t samples[65 * 2]{};

    void Invalidate() noexcept { address = -1; }

    void InvalidateRange(uint32_t data, uint32_t bytes, uint32_t channels) noexcept {
        if (address >= 0 && bytes && uint64_t(address) < uint64_t(data) + bytes &&
            uint64_t(address) + 36ull * channels > data)
            Invalidate();
    }

    template<class Source>
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((always_inline))
#elif defined(_MSC_VER)
    __forceinline
#endif
    StereoSample Read(uint32_t data, uint32_t frame, uint32_t channels, Source source) {
        const int64_t block = int64_t(data) + int64_t(frame / 64) * 36 * channels;
        if (address != block) {
            DecodeXboxAdpcmFront(source(uint32_t(block)), channels, samples);
            address = block;
        }
        const uint32_t right = channels > 1 ? 1 : 0;
        return ReadDecodedStereoFrame(samples + (frame % 64) * (right + 1), right);
    }
};

}  // namespace temp_recomp
