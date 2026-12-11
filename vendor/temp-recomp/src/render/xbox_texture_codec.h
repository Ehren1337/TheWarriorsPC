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
// Extracted from the bundled texture implementation with its original terms.
#pragma once

#include "floating_depth_clear.h"
#include "image_rows.h"
#include "morton_decode.h"
#include "xbox_texture_types.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iterator>
#include <span>
#include <vector>

namespace temp_recomp::xbox_texture {

using gpu::FormatInfo;
using gpu::Host;
using gpu::HostStorage;
using gpu::TextureDesc;

namespace detail {

struct Entry {
    uint32_t id;
    FormatInfo info;
};

// console texture formats (XDK D3DFORMAT values) and how they reach the host
inline constexpr Entry kFormats[] = {
    {UINT32_MAX, {"unknown", 32, false, false, false, Host::None}},
    {0x00, {"L8", 8, true, false, false, Host::BGRA8}},
    {0x01, {"AL8", 8, true, false, false, Host::BGRA8}},
    {0x02, {"A1R5G5B5", 16, true, false, false, Host::BGRA8}},
    {0x03, {"X1R5G5B5", 16, true, false, false, Host::BGRA8}},
    {0x04, {"A4R4G4B4", 16, true, false, false, Host::BGRA8}},
    {0x05, {"R5G6B5", 16, true, false, false, Host::BGRA8}},
    {0x06, {"A8R8G8B8", 32, true, false, false, Host::BGRA8}},
    {0x07, {"X8R8G8B8", 32, true, false, false, Host::BGRA8}},
    {0x0B, {"P8", 8, true, false, false, Host::BGRA8}},
    {0x0C, {"DXT1", 8, false, true, false, Host::BC1}},
    {0x0E, {"DXT3", 16, false, true, false, Host::BC2}},
    {0x0F, {"DXT5", 16, false, true, false, Host::BC3}},
    {0x10, {"LIN_A1R5G5B5", 16, false, false, false, Host::BGRA8}},
    {0x11, {"LIN_R5G6B5", 16, false, false, false, Host::BGRA8}},
    {0x12, {"LIN_A8R8G8B8", 32, false, false, false, Host::BGRA8}},
    {0x13, {"LIN_L8", 8, false, false, false, Host::BGRA8}},
    {0x16, {"LIN_R8B8", 16, false, false, false, Host::BGRA8}},
    {0x17, {"LIN_G8B8", 16, false, false, false, Host::BGRA8}},
    {0x19, {"A8", 8, true, false, false, Host::BGRA8}},
    {0x1A, {"A8L8", 16, true, false, false, Host::BGRA8}},
    {0x1B, {"LIN_AL8", 8, false, false, false, Host::BGRA8}},
    {0x1C, {"LIN_X1R5G5B5", 16, false, false, false, Host::BGRA8}},
    {0x1D, {"LIN_A4R4G4B4", 16, false, false, false, Host::BGRA8}},
    {0x1E, {"LIN_X8R8G8B8", 32, false, false, false, Host::BGRA8}},
    {0x1F, {"LIN_A8", 8, false, false, false, Host::BGRA8}},
    {0x20, {"LIN_A8L8", 16, false, false, false, Host::BGRA8}},
    {0x24, {"YUY2", 16, false, false, false, Host::BGRA8}},
    {0x25, {"UYVY", 16, false, false, false, Host::BGRA8}},
    {0x27, {"L6V5U5", 16, true, false, false, Host::BGRA8}},
    {0x28, {"V8U8", 16, true, false, false, Host::BGRA8}},
    {0x29, {"R8B8", 16, true, false, false, Host::BGRA8}},
    {0x2A, {"D24S8", 32, true, false, true, Host::R32F}},
    {0x2B, {"F24S8", 32, true, false, true, Host::R32F}},
    {0x2C, {"D16", 16, true, false, true, Host::R32F}},
    {0x2D, {"F16", 16, true, false, true, Host::R32F}},
    {0x2E, {"LIN_D24S8", 32, false, false, true, Host::R32F}},
    {0x2F, {"LIN_F24S8", 32, false, false, true, Host::R32F}},
    {0x30, {"LIN_D16", 16, false, false, true, Host::R32F}},
    {0x31, {"LIN_F16", 16, false, false, true, Host::R32F}},
    {0x32, {"L16", 16, true, false, false, Host::BGRA8}},
    {0x33, {"V16U16", 32, true, false, false, Host::BGRA8}},
    {0x35, {"LIN_L16", 16, false, false, false, Host::BGRA8}},
    {0x36, {"LIN_V16U16", 32, false, false, false, Host::BGRA8}},
    {0x37, {"LIN_L6V5U5", 16, false, false, false, Host::BGRA8}},
    {0x38, {"R5G5B5A1", 16, true, false, false, Host::BGRA8}},
    {0x39, {"R4G4B4A4", 16, true, false, false, Host::BGRA8}},
    {0x3A, {"A8B8G8R8", 32, true, false, false, Host::BGRA8}},
    {0x3B, {"B8G8R8A8", 32, true, false, false, Host::BGRA8}},
    {0x3C, {"R8G8B8A8", 32, true, false, false, Host::BGRA8}},
    {0x3D, {"LIN_R5G5B5A1", 16, false, false, false, Host::BGRA8}},
    {0x3E, {"LIN_R4G4B4A4", 16, false, false, false, Host::BGRA8}},
    {0x3F, {"LIN_A8B8G8R8", 32, false, false, false, Host::BGRA8}},
    {0x40, {"LIN_B8G8R8A8", 32, false, false, false, Host::BGRA8}},
    {0x41, {"LIN_R8G8B8A8", 32, false, false, false, Host::BGRA8}},
};

constexpr size_t kFormatIdCount = 256;
static_assert(std::size(kFormats) <= UINT8_MAX + 1);
inline constexpr auto kFormatIndex = [] {
    std::array<uint8_t, kFormatIdCount> index{};
    // Entry zero is the shared fallback. Known Xbox IDs fit in one byte.
    for (size_t i = 1; i < std::size(kFormats); ++i) {
        const auto id = kFormats[i].id;
        if (index.at(id)) throw "Duplicate Xbox texture format";
        index[id] = static_cast<uint8_t>(i);
    }
    return index;
}();

inline uint32_t Log2(uint32_t v) {
    uint32_t n = 0;
    while ((1u << n) < v) n++;
    return n;
}

inline uint8_t Expand5(uint32_t v) { return uint8_t((v << 3) | (v >> 2)); }
inline uint8_t Expand6(uint32_t v) { return uint8_t((v << 2) | (v >> 4)); }
inline uint8_t Expand4(uint32_t v) { return uint8_t(v * 17); }
inline uint8_t Clamp255(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

// one texel to B, G, R, A
inline void Texel(uint32_t fmt, const uint8_t* p, uint8_t* o) {
    uint16_t s16;
    std::memcpy(&s16, p, 2);
    switch (fmt) {
        case 0x00: case 0x13:
            o[0] = o[1] = o[2] = p[0];
            o[3] = 255;
            break;
        case 0x01: case 0x1B:
            o[0] = o[1] = o[2] = o[3] = p[0];
            break;
        case 0x19: case 0x1F:
            o[0] = o[1] = o[2] = 255;
            o[3] = p[0];
            break;
        case 0x1A: case 0x20:
            o[0] = o[1] = o[2] = p[0];
            o[3] = p[1];
            break;
        case 0x02: case 0x10:
            o[0] = Expand5(s16 & 31);
            o[1] = Expand5((s16 >> 5) & 31);
            o[2] = Expand5((s16 >> 10) & 31);
            o[3] = (s16 & 0x8000) ? 255 : 0;
            break;
        case 0x03: case 0x1C:
            o[0] = Expand5(s16 & 31);
            o[1] = Expand5((s16 >> 5) & 31);
            o[2] = Expand5((s16 >> 10) & 31);
            o[3] = 255;
            break;
        case 0x04: case 0x1D:
            o[0] = Expand4(s16 & 15);
            o[1] = Expand4((s16 >> 4) & 15);
            o[2] = Expand4((s16 >> 8) & 15);
            o[3] = Expand4(s16 >> 12);
            break;
        case 0x05: case 0x11:
            o[0] = Expand5(s16 & 31);
            o[1] = Expand6((s16 >> 5) & 63);
            o[2] = Expand5(s16 >> 11);
            o[3] = 255;
            break;
        case 0x06: case 0x12:
            std::memcpy(o, p, 4);
            break;
        case 0x07: case 0x1E:
            std::memcpy(o, p, 3);
            o[3] = 255;
            break;
        case 0x3A: case 0x3F:  // memory R G B A
            o[0] = p[2];
            o[1] = p[1];
            o[2] = p[0];
            o[3] = p[3];
            break;
        case 0x3B: case 0x40:  // memory A R G B
            o[0] = p[3];
            o[1] = p[2];
            o[2] = p[1];
            o[3] = p[0];
            break;
        case 0x3C: case 0x41:  // memory A B G R
            o[0] = p[1];
            o[1] = p[2];
            o[2] = p[3];
            o[3] = p[0];
            break;
        case 0x38: case 0x3D:
            o[3] = (s16 & 1) ? 255 : 0;
            o[0] = Expand5((s16 >> 1) & 31);
            o[1] = Expand5((s16 >> 6) & 31);
            o[2] = Expand5(s16 >> 11);
            break;
        case 0x39: case 0x3E:
            o[3] = Expand4(s16 & 15);
            o[0] = Expand4((s16 >> 4) & 15);
            o[1] = Expand4((s16 >> 8) & 15);
            o[2] = Expand4(s16 >> 12);
            break;
        case 0x28: case 0x17:  // two channels, low byte then high byte
            o[2] = p[0];
            o[1] = p[1];
            o[0] = p[0];
            o[3] = p[1];
            break;
        case 0x29: case 0x16:
            o[2] = p[1];
            o[1] = p[0];
            o[0] = p[0];
            o[3] = p[1];
            break;
        case 0x27: case 0x37:
            o[2] = Expand5(s16 & 31);
            o[1] = Expand5((s16 >> 5) & 31);
            o[0] = Expand6(s16 >> 10);
            o[3] = 255;
            break;
        case 0x32: case 0x35:
            o[0] = o[1] = o[2] = p[1];
            o[3] = 255;
            break;
        case 0x33: case 0x36:
            o[2] = p[1];
            o[1] = p[3];
            o[0] = 0;
            o[3] = 255;
            break;
        default:
            o[0] = o[1] = o[2] = p[0];
            o[3] = 255;
            break;
    }
}

inline float DepthTexel(uint32_t fmt, const uint8_t* p) {
    if (fmt == 0x2A || fmt == 0x2B || fmt == 0x2E || fmt == 0x2F) {
        uint32_t texel;
        std::memcpy(&texel, p, sizeof(texel));
        const uint32_t depth = texel >> 8;
        if (fmt == 0x2A || fmt == 0x2E) return float(depth) / 16777215.0f;
        // Match the code-order representation of a resident F24 target.
        return temp_recomp::StoreF24DepthCode(depth);
    }
    uint16_t texel;
    std::memcpy(&texel, p, sizeof(texel));
    if (fmt == 0x2C || fmt == 0x30) return float(texel) / 65535.0f;
    // F16 reserves raw zero. Other codes use an unsigned 12-bit mantissa
    // and a biased exponent, then normalize by the Xbox depth scale.
    if (!texel) return 0.0f;
    return std::bit_cast<float>(0x3c000000u + (uint32_t(texel) << 11)) / 511.9375f;
}

// One texel of a DXT1, DXT3 or DXT5 block, as B G R A.
inline void BlockTexel(Host format, const uint8_t* block, uint32_t x, uint32_t y, uint8_t* o) {
    const uint32_t at = y * 4 + x;
    const uint8_t* color = block + (format == Host::BC1 ? 0 : 8);
    uint16_t c[2];
    uint32_t picks;
    std::memcpy(c, color, sizeof(c));
    std::memcpy(&picks, color + 4, sizeof(picks));
    const uint32_t pick = picks >> at * 2 & 3;
    const bool four = format != Host::BC1 || c[0] > c[1];
    const std::array<int, 3> first{Expand5(c[0] & 31), Expand6(c[0] >> 5 & 63), Expand5(c[0] >> 11)};
    const std::array<int, 3> second{Expand5(c[1] & 31), Expand6(c[1] >> 5 & 63), Expand5(c[1] >> 11)};
    for (size_t i = 0; i < 3; ++i) {
        const int a = first[i], b = second[i];
        o[i] = uint8_t(pick == 0 ? a : pick == 1 ? b : pick == 2 ? (four ? (2 * a + b) / 3 : (a + b) / 2) : four ? (a + 2 * b) / 3 : 0);
    }
    if (format == Host::BC1) {
        o[3] = !four && pick == 3 ? 0 : 255;
    } else if (format == Host::BC2) {
        o[3] = uint8_t((block[at / 2] >> at % 2 * 4 & 15) * 17);
    } else {
        uint64_t bits;
        std::memcpy(&bits, block, sizeof(bits));
        const int a = block[0], b = block[1], step = int(bits >> (16 + at * 3) & 7);
        o[3] = uint8_t(step == 0 ? a : step == 1 ? b : a > b ? ((8 - step) * a + (step - 1) * b) / 7
                     : step == 6 ? 0 : step == 7 ? 255 : ((6 - step) * a + (step - 1) * b) / 5);
    }
}

inline uint32_t EncodedLevelSize(const TextureDesc& d, const FormatInfo& format, uint32_t level) {
    const uint32_t w = std::max(d.width >> level, 1u);
    const uint32_t h = std::max(d.height >> level, 1u);
    const uint32_t z = std::max(d.depth >> level, 1u);
    if (format.compressed)
        return std::max(1u, (w + 3) / 4) * std::max(1u, (h + 3) / 4) * format.bits * z;
    return w * h * z * format.bits / 8;
}

inline uint64_t BlockMipOffset2D(uint32_t width, uint32_t height, uint32_t level, uint32_t block_bytes) {
    if (!level) return 0;
    const uint32_t blocks_x = std::max(width / 4, 1u);
    const uint32_t blocks_y = std::max(height / 4, 1u);
    const uint32_t first = blocks_x * blocks_y;

    // The block count quarters until one axis reaches a single block, then
    // halves until the other does. Further levels still occupy one block.
    const uint32_t quartered = std::min(level, uint32_t(std::countr_zero(std::min(blocks_x, blocks_y))));
    const uint32_t after_quarters = first >> (2 * quartered);
    const uint32_t halved = std::min(level - quartered, uint32_t(std::countr_zero(after_quarters)));
    const uint32_t after_halves = after_quarters >> halved;
    const uint32_t blocks = 4 * ((first - after_quarters) / 3)
        + 2 * (after_quarters - after_halves) + (level - quartered - halved);
    return uint64_t(blocks) * block_bytes;
}

// A 2x2 tile has four contiguous indices in row order.
inline void DecodePaletteTiles(uint8_t* output, const uint8_t* source, const uint32_t* palette,
                               uint32_t width, uint32_t height, uint32_t x_mask, uint32_t y_mask) noexcept {
    constexpr uint32_t tile_side = 2;
    constexpr uint32_t tile_mask = tile_side * tile_side - 1;
    x_mask &= ~tile_mask;
    y_mask &= ~tile_mask;
    const auto pitch = size_t(width) * 4;
    uint32_t morton_y = 0;
    for (uint32_t y = 0; y < height; y += tile_side, morton_y = NextMortonCoordinate(morton_y, y_mask)) {
        uint32_t morton_x = 0;
        for (uint32_t x = 0; x < width; x += tile_side, morton_x = NextMortonCoordinate(morton_x, x_mask)) {
            const auto* tile = source + (morton_x | morton_y);
            auto* destination = output + y * pitch + size_t(x) * 4;
            const std::array colors{palette[tile[0]], palette[tile[1]],
                                    palette[tile[2]], palette[tile[3]]};
            constexpr size_t row_bytes = 2 * sizeof(uint32_t);
            std::memcpy(destination, colors.data(), row_bytes);
            std::memcpy(destination + pitch, colors.data() + 2, row_bytes);
        }
    }
}

} // namespace detail

// Morton order: bits of x, y and z interleave from the lowest, an axis drops out once its size is used up
inline void SwizzleMasks(uint32_t w, uint32_t h, uint32_t d, uint32_t& mx, uint32_t& my, uint32_t& mz) {
    mx = my = mz = 0;
    uint32_t bit = 1, lx = detail::Log2(w), ly = detail::Log2(h), lz = detail::Log2(d);
    for (uint32_t i = 0; bit && (i < lx || i < ly || i < lz); i++) {
        if (i < lx) {
            mx |= bit;
            bit <<= 1;
        }
        if (i < ly) {
            my |= bit;
            bit <<= 1;
        }
        if (i < lz) {
            mz |= bit;
            bit <<= 1;
        }
    }
}

inline const FormatInfo& Format(uint32_t f) {
    const size_t index = f < detail::kFormatIndex.size() ? detail::kFormatIndex[f] : 0;
    return detail::kFormats[index].info;
}

// Decode the layout fields of a D3DPixelContainer. Resource and address
// validation belong to the caller, which owns the source memory.
inline void DescribeLayout(uint32_t fmt, uint32_t size, TextureDesc& d) {
    // Format: cube bit 2, dimensions bits 4 to 7, format 8 to 15, levels 16 to 19, log2 sizes from bit 20
    d.format = (fmt >> 8) & 0xFF;
    d.cube = fmt & 4;
    uint32_t dims = (fmt >> 4) & 0xF;
    d.levels = std::max<uint32_t>((fmt >> 16) & 0xF, 1);
    if (size) {
        d.width = (size & 0xFFF) + 1;
        d.height = ((size >> 12) & 0xFFF) + 1;
        d.pitch = ((size >> 24) + 1) * 64;
        d.depth = 1;
        d.levels = 1;
        d.linear = true;
    } else {
        d.width = 1u << ((fmt >> 20) & 0xF);
        d.height = 1u << ((fmt >> 24) & 0xF);
        d.depth = dims == 3 ? 1u << ((fmt >> 28) & 0xF) : 1;
        const auto& format = Format(d.format);
        d.linear = !format.swizzled && !format.compressed;
        d.pitch = d.width * format.bits / 8;
    }
}

inline uint32_t LevelSize(const TextureDesc& d, uint32_t level) {
    return d.linear ? d.pitch * d.height : detail::EncodedLevelSize(d, Format(d.format), level);
}

inline uint32_t LevelOffset(const TextureDesc& d, uint32_t level) {
    if (d.linear) return d.pitch * d.height * level;
    if (!level) return 0;
    const auto& format = Format(d.format);
    uint32_t offset = 0;
    for (uint32_t l = 0; l < level; ++l) offset += detail::EncodedLevelSize(d, format, l);
    return offset;
}

inline uint32_t FaceSize(const TextureDesc& d) { return (xbox_texture::LevelOffset(d, d.levels) + 127) & ~127u; }

inline uint32_t TotalSize(const TextureDesc& d) { return d.cube ? xbox_texture::FaceSize(d) * 6 : xbox_texture::LevelOffset(d, d.levels); }

inline bool BorrowTextureLevel(const TextureDesc& d, uint32_t level, uint32_t face,
                        std::span<const uint8_t> bytes, temp_recomp::ImageRows& out) {
    // Exact pass-through formats only. Other formats still use DecodeLevel.
    const FormatInfo& f = Format(d.format);
    bool blocks = f.compressed && (d.format == 0x0C || d.format == 0x0E || d.format == 0x0F);
    bool bgra = d.linear && d.depth == 1 && d.format == 0x12;
    if ((!blocks && !bgra) || (blocks && HostStorage(d, f) != f.host) || !d.width || !d.height || !d.depth || d.levels == 0 || d.levels > 15 ||
        level >= d.levels || face >= (d.cube ? 6u : 1u) || d.width > 32768 || d.height > 32768 || d.depth > 2048)
        return false;
    uint64_t offset = 0;
    if (blocks && !d.linear && !d.cube && d.depth == 1 &&
        std::has_single_bit(d.width) && std::has_single_bit(d.height)) {
        // The 32768 square and 15-level bounds keep this entire BC chain
        // below UINT32_MAX, even with 16-byte blocks.
        offset = detail::BlockMipOffset2D(d.width, d.height, level, f.bits);
    } else {
        uint64_t face_bytes = 0;
        // Keep exact checked strides for all other shapes and cube faces.
        for (uint32_t l = 0; l < d.levels; ++l) {
            uint64_t w = std::max(d.width >> l, 1u), h = std::max(d.height >> l, 1u), z = std::max(d.depth >> l, 1u);
            uint64_t n = d.linear ? uint64_t(d.pitch) * d.height : ((w + 3) / 4) * ((h + 3) / 4) * f.bits * z;
            if (l < level) offset += n;
            face_bytes += n;
        }
        if (face_bytes > UINT32_MAX - 127) return false;
        if (d.cube) offset += face * ((face_bytes + 127) & ~uint64_t(127));
    }
    uint32_t w = d.linear ? d.width : std::max(d.width >> level, 1u);
    uint32_t h = d.linear ? d.height : std::max(d.height >> level, 1u);
    uint32_t slices = d.linear ? 1u : std::max(d.depth >> level, 1u);
    if (blocks && slices > 1) return false;  // the slices interleave, DecodeLevel separates them
    uint32_t row_bytes = blocks ? ((w + 3) / 4) * f.bits : w * 4;
    uint32_t rows = blocks ? (h + 3) / 4 : h;
    uint32_t pitch = blocks ? row_bytes : d.pitch;
    if (offset > bytes.size() || !temp_recomp::ImageRegionFits(bytes.size() - size_t(offset), pitch, row_bytes, rows, slices))
        return false;
    temp_recomp::ImageRows result{bytes.subspan(size_t(offset)), pitch, row_bytes, rows, slices};
    out = result;
    return true;
}

inline void DecodeLevel(const TextureDesc& d, uint32_t level, uint32_t face, const uint8_t* guest, const uint32_t* palette,
                 std::vector<uint8_t>& out, uint32_t& row_pitch) {
    const FormatInfo& f = Format(d.format);
    uint32_t w = d.linear ? d.width : std::max(d.width >> level, 1u);
    uint32_t h = d.linear ? d.height : std::max(d.height >> level, 1u);
    uint32_t z = d.linear ? 1 : std::max(d.depth >> level, 1u);
    const uint8_t* src = guest + (d.cube ? face * xbox_texture::FaceSize(d) : 0) + xbox_texture::LevelOffset(d, level);
    if (f.compressed) {
        uint32_t bw = std::max(1u, (w + 3) / 4), bh = std::max(1u, (h + 3) / 4);
        if (HostStorage(d, f) == Host::BGRA8) {
            row_pitch = w * 4;
            out.resize(size_t(row_pitch) * h * z);
            uint8_t* o = out.data();
            for (uint32_t slice = 0; slice < z; ++slice) {
                const uint32_t first = slice & ~3u, group = std::min(z - first, 4u);
                for (uint32_t y = 0; y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x, o += 4) {
                        const size_t block = size_t(first) * bw * bh + size_t(y / 4 * bw + x / 4) * group + (slice - first);
                        detail::BlockTexel(f.host, src + block * f.bits, x & 3, y & 3, o);
                    }
            }
            return;
        }
        row_pitch = bw * f.bits;
        if (z == 1) {
            out.assign(src, src + size_t(row_pitch) * bh);
            return;
        }
        // A volume keeps the blocks of up to four neighbouring slices together.
        const size_t slice_bytes = size_t(row_pitch) * bh;
        out.resize(slice_bytes * z);
        for (uint32_t first = 0; first < z; first += 4) {
            const uint32_t group = std::min(z - first, 4u);
            for (size_t at = 0; at < slice_bytes; at += f.bits)
                for (uint32_t slice = first; slice < first + group; ++slice, src += f.bits)
                    std::memcpy(&out[slice * slice_bytes + at], src, f.bits);
        }
        return;
    }
    if (f.host == Host::R32F) {
        row_pitch = w * 4;
        out.resize(size_t(row_pitch) * h * z);
        float* o = reinterpret_cast<float*>(out.data());
        uint32_t bpp = f.bits / 8;
        if (d.linear) {
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                    *o++ = detail::DepthTexel(d.format, src + y * d.pitch + x * bpp);
        } else {
            uint32_t mx, my, mz;
            SwizzleMasks(w, h, z, mx, my, mz);
            // The depth conversion accepts the first slice, as before.
            temp_recomp::WalkMortonTexels(w, h, 1, mx, my, mz, [&](uint32_t offset) {
                *o++ = detail::DepthTexel(d.format, src + offset * bpp);
            });
        }
        return;
    }
    row_pitch = w * 4;
    out.resize(size_t(row_pitch) * h * z);
    uint32_t bpp = f.bits / 8;
    if (d.format == 0x24 || d.format == 0x25) {
        // packed 4:2:2, two pixels share chroma
        bool yuy2 = d.format == 0x24;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x + 1 < w + 1; x += 2) {
                const uint8_t* p = src + y * d.pitch + x * 2;
                int y0 = yuy2 ? p[0] : p[1], u = yuy2 ? p[1] : p[0], y1 = yuy2 ? p[2] : p[3], v = yuy2 ? p[3] : p[2];
                for (int k = 0; k < 2 && x + uint32_t(k) < w; k++) {
                    int c = (k ? y1 : y0) - 16, dd = u - 128, e = v - 128;  // BT.601 studio range
                    uint8_t* o = &out[(y * w + x + uint32_t(k)) * 4];
                    o[2] = detail::Clamp255((298 * c + 409 * e + 128) >> 8);
                    o[1] = detail::Clamp255((298 * c - 100 * dd - 208 * e + 128) >> 8);
                    o[0] = detail::Clamp255((298 * c + 516 * dd + 128) >> 8);
                    o[3] = 255;
                }
            }
        return;
    }
    if (d.linear) {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) detail::Texel(d.format, src + y * d.pitch + x * bpp, &out[(y * w + x) * 4]);
        return;
    }
    uint32_t mx, my, mz;
    SwizzleMasks(w, h, z, mx, my, mz);
    uint8_t* output = out.data();
    if (d.format == 0x0B && palette) {
        if (z == 1 && w >= 2 && h >= 2 && std::has_single_bit(w) && std::has_single_bit(h)) {
            detail::DecodePaletteTiles(output, src, palette, w, h, mx, my);
            return;
        }
        temp_recomp::WalkMortonTexels(w, h, z, mx, my, mz, [&](uint32_t offset) {
            std::memcpy(output, &palette[src[offset]], 4);
            output += 4;
        });
    } else {
        temp_recomp::WalkMortonTexels(w, h, z, mx, my, mz, [&](uint32_t offset) {
            detail::Texel(d.format, src + size_t(offset) * bpp, output);
            output += 4;
        });
    }
}

inline uint32_t LinearColorFormat(uint32_t f) {
    switch (f) {
        case 0x06: return 0x12;
        case 0x07: return 0x1E;
        case 0x05: return 0x11;
        case 0x02: return 0x10;
        case 0x03: return 0x1C;
        default: return Format(f).swizzled ? 0x1E : (f ? f : 0x1E);
    }
}

inline uint32_t LinearDepthFormat(uint32_t f) {
    switch (f) {
        case 0x2A: return 0x2E;
        case 0x2B: return 0x2F;
        case 0x2C: return 0x30;
        case 0x2D: return 0x31;
        default: return Format(f).depth ? f : 0x2E;
    }
}

} // namespace temp_recomp::xbox_texture
