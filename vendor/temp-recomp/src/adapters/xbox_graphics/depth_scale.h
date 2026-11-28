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
// Carried forward from runtime/xdk/depth_scale.h.
#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace xdk {
// Source-format conversion belongs at the compatibility boundary. Native
// renderers consume an explicit floating depth scale, never this format word.
// Return raw float bits: the source helper stores constants without FP math.
// No surface is a distinct caller policy; unsupported formats are not D24.
constexpr std::optional<uint32_t> DepthScaleBits(uint32_t format_word) {
    switch ((format_word >> 8) & 0xff) {
        case 0x2a: case 0x2e: return 0x4b7fffffu; // D24S8
        case 0x2b: case 0x2f: return 0x7149f2cau; // F24S8
        case 0x2c: case 0x30: return 0x477fff00u; // D16
        case 0x2d: case 0x31: return 0x43fff800u; // F16
        default: return {};
    }
}

inline uint32_t TargetDepthScaleBits(uint32_t header, uint32_t format) {
    // Null depth has a renderer default. Its guest scale word stays untouched.
    if (!header) return 0x4b7fffffu;
    const auto bits = DepthScaleBits(format);
    if (!bits) throw std::invalid_argument("Unsupported source depth format");
    return *bits;
}

} // namespace xdk
