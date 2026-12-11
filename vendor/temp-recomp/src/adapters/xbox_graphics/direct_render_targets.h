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
// Direct target transaction carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "depth_surface_metadata.h"
#include "inline_raster_state.h"
#include "surface_sample_scale.h"
#include "../../render/native_graphics_state.h"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace xdk {

struct TargetDeviceFields {
    uint32_t color, depth, depth_scale, depth_pitch, width, height;
    std::optional<uint32_t> vertex_shader;
};

// The binding drains the source under its device lock before entering
// this transaction. Guest writes, reference effects and viewport publication
// stay in their original order.
template<class Host>
void SetDirectRenderTargets(gpu::State& state, InlineRasterState& raster, bool& raw_color_layout_changed,
                            TargetDeviceFields fields, uint32_t requested_color, uint32_t depth, Host& host) {
    const uint32_t color = requested_color ? requested_color : host.DeviceWord(fields.color);
    const auto depth_surface = host.Surface(depth);
    const auto depth_scale = TargetDepthScaleBits(depth_surface.header, depth_surface.format);
    const auto depth_metadata = depth ? DescribeDepthSurface(depth_surface.format, depth_surface.size)
                                      : std::optional<DepthSurfaceMetadata>{};
    if (depth && !depth_metadata) throw std::invalid_argument("Unsupported native depth metadata");

    host.RestoreBacking(color, false);
    host.RestoreBacking(depth, true);
    host.RetainReference(color);
    const uint32_t old_color = host.DeviceWord(fields.color), old_depth = host.DeviceWord(fields.depth);
    host.SetDeviceWord(fields.color, color);
    host.SetDeviceWord(fields.depth, depth);
    host.RetainReference(depth);
    host.ReleaseReference(old_color);
    host.ReleaseReference(old_depth);

    state.rt = host.Surface(color);
    state.Mark(&state.rt, sizeof(state.rt));
    raw_color_layout_changed = false;
    state.zs = depth_surface;
    state.Mark(&state.zs, sizeof(state.zs));
    PublishSurfaceSamples(state, {});  // targets set here hold one sample a pixel
    // Re-emit the requested enables when an API call reattaches depth.
    raster.Write(0x30c, depth && host.RequestedRenderState(gpu::kRsZEnable) ? 1 : 0);
    raster.Write(0x32c, depth && host.RequestedRenderState(gpu::kRsStencilEnable) ? 1 : 0);
    if (depth) {
        host.SetDeviceWord(fields.depth_scale, depth_scale);
        host.SetDeviceWord(fields.depth_pitch, depth_metadata->pitch_bytes);
    }

    if (fields.vertex_shader) {
        const auto shader = host.DeviceWord(*fields.vertex_shader);
        if (shader && (host.ReadWord(shader + 4) & 2)) host.RefreshFixedProgram();
    }
    uint32_t width, height;
    host.SurfaceSize(state.rt, width, height);
    host.SetDeviceWord(fields.width, width);
    host.SetDeviceWord(fields.height, height);
    host.PublishViewport(std::array<uint32_t, 6>{0, 0, width, height, 0, 0x3f800000});
    host.ReclaimReleasedBackings();
}

} // namespace xdk

