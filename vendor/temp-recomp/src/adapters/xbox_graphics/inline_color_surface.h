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
// Carried forward from runtime/xdk/inline_color_surface.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include "../../render/xbox_texture_bridge.h"
#include <stdexcept>
namespace xdk {
template<class CheckBacking>
void ValidateInlineColorOffset(uint32_t current,uint32_t offset,
    uint32_t physical_bytes,uint32_t kernel_bytes,uint64_t extent,bool compatible,
    bool primitive_active,CheckBacking&&check_backing){
    if(!compatible||primitive_active||!extent||extent>physical_bytes||
       current<kernel_bytes||offset<kernel_bytes||(current&63)||(offset&63)||
       uint64_t(current)+extent>physical_bytes||uint64_t(offset)+extent>physical_bytes)
        throw std::invalid_argument("Unsupported inline color target offset");
    if(!check_backing(current,uint32_t(extent))||!check_backing(offset,uint32_t(extent)))
        throw std::invalid_argument("Unmapped inline color target offset");
}
// A raw offset changes storage identity, not the API container or dimensions.
template<class CheckBacking>
gpu::Surface RetargetInlineColorSurface(const gpu::Surface&current,uint32_t offset,
    uint32_t physical_bytes,uint32_t kernel_bytes,uint64_t extent,bool compatible,
    bool primitive_active,CheckBacking&&check_backing){
    if(!current.header||gpu::SurfaceDescribed(current.native))
        throw std::invalid_argument("Unsupported inline color target container");
    ValidateInlineColorOffset(current.data,offset,physical_bytes,kernel_bytes,
        extent,compatible,primitive_active,check_backing);
    auto target=current;target.data=offset;return target;
}

struct InlineColorBacking {
    uint32_t physical_bytes, kernel_bytes;
    bool compatible, primitive_active;
};

// WithBacking supplies the existing lease only for validation and capture.
// API headers still describe layout outside that lease, as in the source call.
template<class Host>
gpu::Surface CaptureRetargetedColor(const gpu::Surface& current, uint32_t offset,
                                   InlineColorBacking backing, Host& host) {
    if (!current.header) {
        auto description = host.DescribeRawColor(current);
        const uint64_t extent = uint64_t(description.pitch) * description.height;
        return host.WithBacking([&](auto&& contains) {
            ValidateInlineColorOffset(host.PhysicalAddress(description.data), offset, backing.physical_bytes,
                backing.kernel_bytes, extent, backing.compatible, backing.primitive_active,
                [&](uint32_t at, uint32_t n) { return contains(host.VirtualAddress(at), n); });
            description.data = host.VirtualAddress(offset);
            return host.CaptureRawColor(description);
        });
    }

    gpu::TextureDesc description;
    if (!host.ReadContainer(current.header, description))
        throw std::invalid_argument("Inline color offset without a surface container");
    const auto& format = gpu::Format(description.format);
    host.TraceContainer(description);
    const bool supported = backing.compatible && !description.cube && description.depth == 1 &&
        description.levels == 1 && !format.depth && !format.compressed && format.host != gpu::Host::None &&
        description.width && description.height && description.width < 16384 && description.height < 16384;
    const uint64_t extent = description.linear ? uint64_t(description.pitch) * description.height
        : uint64_t(description.width) * description.height * format.bits / 8;
    return host.WithBacking([&](auto&& contains) {
        return RetargetInlineColorSurface(current, offset, backing.physical_bytes, backing.kernel_bytes, extent,
            supported, backing.primitive_active,
            [&](uint32_t at, uint32_t n) { return contains(host.VirtualAddress(at), n); });
    });
}


} // namespace xdk
