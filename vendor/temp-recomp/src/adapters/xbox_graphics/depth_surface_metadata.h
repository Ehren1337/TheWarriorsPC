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
// Carried forward from runtime/xdk/depth_surface_metadata.h.
#pragma once
#include "depth_scale.h"
#include <stdexcept>
namespace xdk {
struct DepthSurfaceMetadata {uint32_t scale_bits,pitch_bytes;};
constexpr void RequireDepthPitchLayout(uint32_t device_bytes,uint32_t pitch_offset){
    if((pitch_offset&3)||device_bytes<4||pitch_offset>device_bytes-4)
        throw std::invalid_argument("Unknown native depth pitch field");
}
// CPU compatibility metadata only. Native targets retain their own GPU storage.
// Preserve the source library's nonzero-Size decision and full32-bit pitch.
constexpr std::optional<DepthSurfaceMetadata>DescribeDepthSurface(uint32_t format,uint32_t size){
    const auto scale=DepthScaleBits(format);if(!scale)return {};
    const auto code=(format>>8)&0xff;
    const uint32_t bytes=(code==0x2c||code==0x2d||code==0x30||code==0x31)?2:4;
    const uint32_t pitch=size?((size>>24)+1)*64:(1u<<((format>>20)&15))*bytes;
    return DepthSurfaceMetadata{*scale,pitch};
}
}
