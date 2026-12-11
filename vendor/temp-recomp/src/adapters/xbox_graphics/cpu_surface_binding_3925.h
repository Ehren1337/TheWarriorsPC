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
// Carried forward from runtime/xdk/device_3925.inc.
#pragma once

#include "simple_state.h"
#include "surface_binding_record_3925.h"
#include "surface_sample_scale.h"
#include "../../render/native_graphics_state.h"

#include <span>

namespace xdk {

struct CpuTargetMemory3925 {
    uint32_t device, device_slot, format_table, render_states;
    uint32_t physical_bytes, kernel_bytes;
};

// The older CPU setter publishes its own references and device fields. Capture
// the new view in source order, including when a nested viewport reads it.
template<class ReadTarget>
void CaptureCpuTargets3925(gpu::State& state, bool& layout_changed, uint32_t color_field,
                           uint32_t depth_field, ReadTarget&& read_target) {
    state.rt = read_target(color_field);
    state.Mark(&state.rt, sizeof(state.rt));
    state.zs = read_target(depth_field);
    state.Mark(&state.zs, sizeof(state.zs));
    layout_changed = false;
}

// Capture the records under one backing lease. The return value owns no lease,
// so target publication and legacy register writes occur after it is dropped.
template<class Acquire>
bool ConsumeCpuTargetPacket3925(gpu::State& state, std::span<uint32_t, simple::kWordCount> readback, bool& layout_changed,
    CpuTargetMemory3925 memory, uint32_t head, uint32_t source, uint32_t words,
    bool active_primitive, bool dma_changed, bool inside_cpu_setter, Acquire&& acquire) {
    constexpr uint32_t color_field = 0x40c;
    constexpr uint32_t depth_field = 0x410;
    constexpr uint32_t display_surface = 0x2150;
    constexpr uint32_t multisample_field = 134 * 4;
    const bool binding = head == 0xc020c && words == 3;
    const bool format = head == 0x40208 && words == 1;
    if (!binding && !format) return false;
    if (active_primitive) throw std::invalid_argument("Older target binding inside an active primitive");
    if (dma_changed) return false;

    std::array<uint32_t, 3> values{};
    gpu::Surface color, depth;
    SurfaceBindingRegisters3925 expected;
    {
        auto io = acquire();
        if (!io.Contains(memory.device_slot, 4) || io.ReadWord(memory.device_slot) != memory.device ||
            !io.Contains(memory.device + color_field, 8) || !io.Contains(source, words * 4) ||
            !io.Contains(memory.format_table, 64) || !io.Contains(memory.render_states + multisample_field, 4))
            throw std::invalid_argument("Unmapped older target binding context");

        for (uint32_t n = 0; n < words; ++n) values[n] = io.ReadWord(source + n * 4);
        const auto rt = io.ReadWord(memory.device + color_field);
        const auto zs = io.ReadWord(memory.device + depth_field);
        if (!rt) return false;

        const auto surface = [&](uint32_t at) {
            if (!io.Contains(at, 20) || (io.ReadWord(at) & 0x70000) != 0x50000)
                throw std::invalid_argument("Invalid older target surface record");
            return io.ReadSurface(at);
        };
        color = surface(rt);
        if (zs) depth = surface(zs);

        const auto format_entry = [&](const gpu::Surface& target) {
            const uint32_t code = (target.format >> 8) & 255;
            if (code >= 64) throw std::invalid_argument("Unknown older target pixel format");
            return io.ReadByte(memory.format_table + code);
        };
        const uint8_t color_entry = format_entry(color);
        const uint8_t depth_entry = zs ? format_entry(depth) : 0;
        const auto record = [](const gpu::Surface& target) {
            return SurfaceBindingRecord3925{target.data, target.format, target.size};
        };
        expected = SurfaceRegisters3925(record(color), zs ? std::optional(record(depth)) : std::nullopt,
            color_entry, depth_entry, io.ReadWord(memory.render_states + multisample_field),
            rt == memory.device + display_surface);

        const auto validate_backing = [&](const gpu::Surface& target, uint8_t entry, bool colour) {
            const auto pitch = SurfacePitch3925(record(target), entry);
            const auto height = target.size ? ((target.size >> 12) & 0xfff) + 1 : 1u << ((target.format >> 24) & 15);
            const uint64_t bytes = uint64_t(pitch) * height;
            if (!pitch || pitch > 0xffff || !bytes || bytes > memory.physical_bytes)
                throw std::invalid_argument("Unmapped older target allocation");
            // A colour surface at address 0 has no memory: depth-only passes bind one with colour writes off.
            if (colour && !target.data) return;
            if (target.data < memory.kernel_bytes || (target.data & 63) ||
                uint64_t(target.data) + bytes > memory.physical_bytes ||
                !io.ContainsPhysical(target.data, uint32_t(bytes)))
                throw std::invalid_argument("Unmapped older target allocation");
        };
        validate_backing(color, color_entry, true);
        if (zs) validate_backing(depth, depth_entry, false);
    }

    if (binding && values != expected.binding) return false;
    if (format && values[0] != expected.format) return false;
    const auto same_storage = [](const gpu::Surface& a, const gpu::Surface& b) {
        return a.header == b.header && a.data == b.data && a.format == b.format && a.size == b.size;
    };
    if (format && (!same_storage(state.rt, color) || !same_storage(state.zs, depth))) return false;

    // Outside the original setter the pitch/offset packet requires a known layout.
    if (binding && !inside_cpu_setter && (layout_changed || state.rt.format != color.format ||
        state.rt.size != color.size || state.zs.format != depth.format || state.zs.size != depth.size))
        return false;
    if (binding) {
        state.rt = color;
        state.Mark(&state.rt, sizeof(state.rt));
        state.zs = depth;
        state.Mark(&state.zs, sizeof(state.zs));
    }
    if (format) PublishSurfaceSamples(state, SurfaceSampleScale(values[0]));
    for (uint32_t n = 0; n < words; ++n) readback[((head & 0x1ffc) / 4) + n] = values[n];
    layout_changed = false;
    return true;
}

} // namespace xdk

