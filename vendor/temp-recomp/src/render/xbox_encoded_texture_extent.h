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
// Encoded extent validation retained from the bundled native image source.
#pragma once

#include "power_of_two_mip_prefix.h"

#include <algorithm>
#include <bit>
#include <cstdint>

namespace temp_recomp {

// Return the complete encoded byte extent before any guest pointer is formed.
// The caller supplies decoded dimensions and the source format, independently
// of guest addresses, read callbacks and GPU upload ownership.
template<class Description, class Format>
uint32_t XboxEncodedTextureBytes(const Description& image, const Format& format) {
    if (!image.width || !image.height || !image.depth || !image.levels || image.levels > 15)
        return 0;

    uint64_t face = 0;
    if (image.linear) {
        const uint64_t level = uint64_t(image.pitch) * image.height;
        if (level > UINT32_MAX / image.levels) return 0;
        face = level * image.levels;
    } else if (image.depth == 1 && image.width <= 32768 && image.height <= 32768 &&
               std::has_single_bit(image.width) && std::has_single_bit(image.height) &&
               (format.compressed || format.bits % 8 == 0)) {
        const auto width = format.compressed ? std::max(image.width / 4, 1u) : image.width;
        const auto height = format.compressed ? std::max(image.height / 4, 1u) : image.height;
        const auto unit = format.compressed ? format.bits : format.bits / 8;
        face = PowerOfTwoMipPrefix(width, height, image.levels) * unit;
    } else {
        for (uint32_t mip = 0; mip < image.levels; ++mip) {
            const uint64_t width = std::max(image.width >> mip, 1u);
            const uint64_t height = std::max(image.height >> mip, 1u);
            const uint64_t depth = std::max(image.depth >> mip, 1u);
            const uint64_t bytes = format.compressed
                ? ((width + 3) / 4) * ((height + 3) / 4) * format.bits * depth
                : width * height * depth * format.bits / 8;
            if (bytes > UINT32_MAX || face > UINT32_MAX - bytes) return 0;
            face += bytes;
        }
    }
    if (face > UINT32_MAX) return 0;
    if (image.cube) face = ((face + 127) & ~uint64_t(127)) * 6;
    return face <= UINT32_MAX ? uint32_t(face) : 0;
}

} // namespace temp_recomp
