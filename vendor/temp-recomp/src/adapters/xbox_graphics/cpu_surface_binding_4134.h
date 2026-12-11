// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// XDK 4134 SetRenderTarget emits one register per packet, twice each, between
// no-operations: pitch (020C), colour (0210) and depth (0214). Swap emits 0210
// again after it rotated the buffers.
#pragma once

#include "surface_binding_record_3925.h"
#include "xdk/simple_state.h"
#include "../../render/native_graphics_state.h"

#include <cstdio>
#include <span>
#include <stdexcept>

namespace xdk {

struct CpuTargetMemory4134 {
    uint32_t device, device_slot, color_field, depth_field, format_table;
    uint32_t physical_bytes, kernel_bytes;
};

// True when the packet repeats the binding the library's own device record
// already holds: the record's surfaces then become the native targets. Any
// other value is left to the general register path. The record is read under
// one backing lease, which ends before anything is published.
template<class Acquire>
bool ConsumeCpuTargetWord4134(gpu::State& state, std::span<uint32_t, simple::kWordCount> readback,
    bool& layout_changed, CpuTargetMemory4134 memory, uint32_t head, uint32_t source, uint32_t words,
    bool active_primitive, bool dma_changed, bool inside_cpu_setter, Acquire&& acquire) {
    const uint32_t method = head & 0x1ffc;
    if (words != 1 || (head != 0x4020c && head != 0x40210 && head != 0x40214)) return false;
    if (active_primitive) throw std::invalid_argument("Target binding inside an active primitive");
    if (dma_changed) return false;

    uint32_t value = 0;
    gpu::Surface color, depth;
    {
        auto io = acquire();
        if (!io.Contains(memory.device_slot, 4) || io.ReadWord(memory.device_slot) != memory.device ||
            !io.Contains(memory.device + memory.color_field, 4) ||
            !io.Contains(memory.device + memory.depth_field, 4) || !io.Contains(source, 4) ||
            !io.Contains(memory.format_table, 64))
            throw std::invalid_argument("Unmapped target binding context");
        value = io.ReadWord(source);
        const auto rt = io.ReadWord(memory.device + memory.color_field);
        const auto zs = io.ReadWord(memory.device + memory.depth_field);
        if (!rt) return false;

        const auto surface = [&](uint32_t at) {
            if (!io.Contains(at, 20) || (io.ReadWord(at) & 0x70000) != 0x50000)
                throw std::invalid_argument("Invalid target surface record");
            return io.ReadSurface(at);
        };
        color = surface(rt);
        if (zs) depth = surface(zs);

        const auto pitch = [&](const gpu::Surface& target, bool colour) {
            const uint32_t code = (target.format >> 8) & 255;
            if (code >= 64) throw std::invalid_argument("Unknown target pixel format");
            const auto bytes = SurfacePitch3925({target.data, target.format, target.size},
                                                io.ReadByte(memory.format_table + code));
            const auto height = target.size ? ((target.size >> 12) & 0xfff) + 1 : 1u << ((target.format >> 24) & 15);
            const uint64_t size = uint64_t(bytes) * height;
            // A colour surface at address 0 has no memory: depth-only passes bind one with colour writes off.
            if (colour && !target.data && bytes && bytes <= 0xffff && size <= memory.physical_bytes) return bytes;
            if (!bytes || bytes > 0xffff || size > memory.physical_bytes || target.data < memory.kernel_bytes ||
                (target.data & 63) || uint64_t(target.data) + size > memory.physical_bytes ||
                !io.ContainsPhysical(target.data, uint32_t(size))) {
                char text[128];
                std::snprintf(text, sizeof(text), "Unmapped target allocation: surface %08X data %08X format %08X size %08X pitch %u",
                              target.header, target.data, target.format, target.size, bytes);
                throw std::invalid_argument(text);
            }
            return bytes;
        };
        const auto color_pitch = pitch(color, true);
        const auto depth_pitch = zs ? pitch(depth, false) : 0;
        // Without a depth surface the library leaves the depth pitch half undefined.
        const bool same = method == 0x210 ? value == color.data
                        : method == 0x214 ? value == (zs ? depth.data : 0)
                                          : (value & 0xffff) == color_pitch && (!zs || value >> 16 == depth_pitch);
        if (!same) return false;
    }

    const auto same_record = [](const gpu::Surface& a, const gpu::Surface& b) {
        return a.header == b.header && a.data == b.data && a.format == b.format && a.size == b.size;
    };
    // Outside the original setter the packets only repeat a layout that is already native.
    if (!inside_cpu_setter && (layout_changed || state.rt.format != color.format || state.rt.size != color.size ||
                               state.zs.format != depth.format || state.zs.size != depth.size))
        return false;
    if (!same_record(state.rt, color)) {
        state.rt = color;
        state.Mark(&state.rt, sizeof(state.rt));
    }
    if (!same_record(state.zs, depth)) {
        state.zs = depth;
        state.Mark(&state.zs, sizeof(state.zs));
    }
    readback[method / 4] = value;
    layout_changed = false;
    return true;
}

} // namespace xdk
