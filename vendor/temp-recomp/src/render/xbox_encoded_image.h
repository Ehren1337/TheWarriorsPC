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
// The encoded-level logic comes from the project's bundled NativeImageSource.
#pragma once

#include "gpu_image_decode.h"
#include "power_of_two_mip_prefix.h"
#include "xbox_texture_types.h"

namespace temp_recomp {

// The caller owns the immutable image and palette spans for the duration of
// decoding or staging. Inspect once to share the checked face layout across
// the mips, without retaining any data beyond that call's upload.
class XboxEncodedImage {
public:
    static std::optional<XboxEncodedImage> Inspect(const gpu::TextureDesc& description,
        std::span<const uint8_t> bytes, const uint32_t* palette) {
        const auto& d = description;
        if (!d.width || !d.height || d.width > 32768 || d.height > 32768 ||
            d.depth != 1 || !d.levels || d.levels > 15 || (d.linear && d.levels != 1) ||
            (d.cube && d.width != d.height)) return std::nullopt;

        using Encoding = GpuImageEncoding;
        Encoding encoding;
        switch (d.format) {
        case 0x06: case 0x12: encoding = Encoding::Bgra8; break;
        case 0x07: case 0x1e: encoding = Encoding::Bgrx8; break;
        case 0x05: case 0x11: encoding = Encoding::Bgr565; break;
        case 0x02: case 0x10: encoding = Encoding::Bgra1555; break;
        case 0x03: case 0x1c: encoding = Encoding::Bgrx1555; break;
        case 0x04: case 0x1d: encoding = Encoding::Bgra4444; break;
        case 0x00: case 0x13: encoding = Encoding::L8; break;
        case 0x01: case 0x1b: encoding = Encoding::Al8; break;
        case 0x19: case 0x1f: encoding = Encoding::A8; break;
        case 0x1a: case 0x20: encoding = Encoding::La8; break;
        case 0x0b:
            if (d.linear || !palette) return std::nullopt;
            encoding = Encoding::Palette8;
            break;
        default: return std::nullopt;
        }

        const auto unit = GpuImageUnit(encoding);
        const bool power_of_two = std::has_single_bit(d.width) && std::has_single_bit(d.height);
        const auto face_bytes = d.linear ? uint64_t(d.pitch) * d.height
            : TexelsBefore(d, d.levels, power_of_two) * unit;
        if (face_bytes > UINT32_MAX) return std::nullopt;
        const auto stride = d.cube ? (face_bytes + 127) & ~uint64_t(127) : face_bytes;
        if (stride > UINT32_MAX || stride * (d.cube ? 6u : 1u) > bytes.size())
            return std::nullopt;

        const auto colours = encoding == Encoding::Palette8
            ? std::span<const uint32_t>(palette, 256) : std::span<const uint32_t>{};
        return XboxEncodedImage(d, bytes, colours, encoding, unit, uint32_t(stride), power_of_two);
    }

    bool Level(uint32_t face, uint32_t level, GpuImageInput& output,
               GpuImageDecodePlan* decode_plan = nullptr) const {
        if (face >= (description_.cube ? 6u : 1u) || level >= description_.levels)
            return false;
        const auto width = std::max(description_.width >> level, 1u);
        const auto height = std::max(description_.height >> level, 1u);
        const auto offset = uint64_t(face_stride_) * face +
            TexelsBefore(description_, level, power_of_two_) * unit_;
        const auto size = description_.linear ? uint64_t(description_.pitch) * height : uint64_t(width) * height * unit_;
        const GpuImageInput input{bytes_.subspan(size_t(offset), size_t(size)), palette_, encoding_,
                                  width, height, description_.pitch, !description_.linear};
        const auto plan = PlanGpuImageDecode(input);
        if (!plan) return false;
        output = input;
        if (decode_plan) *decode_plan = *plan;
        return true;
    }

private:
    XboxEncodedImage(const gpu::TextureDesc& description, std::span<const uint8_t> bytes,
        std::span<const uint32_t> palette, GpuImageEncoding encoding, uint32_t unit,
        uint32_t stride, bool power_of_two)
        : description_(description), bytes_(bytes), palette_(palette), encoding_(encoding),
          unit_(unit), face_stride_(stride), power_of_two_(power_of_two) {}

    static uint64_t TexelsBefore(const gpu::TextureDesc& d, uint32_t levels, bool power_of_two) {
        if (power_of_two) return PowerOfTwoMipPrefix(d.width, d.height, levels);
        uint64_t texels = 0;
        for (uint32_t level = 0; level < levels; ++level)
            texels += uint64_t(std::max(d.width >> level, 1u)) * std::max(d.height >> level, 1u);
        return texels;
    }

    gpu::TextureDesc description_;
    std::span<const uint8_t> bytes_;
    std::span<const uint32_t> palette_;
    GpuImageEncoding encoding_;
    uint32_t unit_, face_stride_;
    bool power_of_two_;
};

} // namespace temp_recomp
