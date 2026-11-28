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
// Carried forward from the project's bundled runtime/xdk/device_3925.inc.
#pragma once

#include "framebuffer.h"
#include "framebuffer_record_3925.h"
#include "presentation_record_3925.h"
#include "../../runtime/guest_memory.h"

#include <array>
#include <cstring>
#include <mutex>

namespace temp_recomp {

struct DeviceCreateBindings3925 {
    uint32_t device, publication, shadow_publication, render_states, format_table, pitch_table;
    uint32_t device_bytes, push, threshold, render_target, depth, z_scale, shader, shader_handle;
    uint32_t blank_version, blank_callback, blank_event, blank_count;

    constexpr bool ValidLayout() const {
        return device_bytes == xdk::FramebufferLayout3925::device_bytes && push == 0 && threshold == 4 &&
            render_target == 0x40c && depth == 0x410 && z_scale == 0x4f8 &&
            shader == 0x470 && shader_handle == 0x474 && blank_version == 3925 &&
            blank_callback == 0x24ec && blank_event == 0x24f0 && blank_count == 0x2b28;
    }
};

struct DeviceStartupStorage3925 {
    uint32_t& width;
    uint32_t& height;
    uint32_t& scanout_format;
    uint32_t& color_count;
    std::array<uint32_t, 3>& colors;
    uint32_t& depth;
    xdk::FramebufferMode& mode;
};

template<class Host>
class DeviceFramebufferIo3925 {
    Host& host_;
    const DeviceCreateBindings3925& bindings_;
    std::array<uint32_t, 16> pitch_choices_{};

public:
    DeviceFramebufferIo3925(Host& host, const DeviceCreateBindings3925& bindings)
        : host_(host), bindings_(bindings) {}

    uint8_t FormatEntry(uint32_t format) {
        auto lease = host_.AcquireBacking();
        if (format >= 64 || !lease.Contains(bindings_.format_table + format, 1))
            throw std::invalid_argument("Unmapped older pixel-format entry");
        return *static_cast<const uint8_t*>(host_.Pointer(bindings_.format_table + format));
    }
    std::span<const uint32_t> PitchChoices() {
        auto lease = host_.AcquireBacking();
        if (!lease.Contains(bindings_.pitch_table, sizeof(pitch_choices_)))
            throw std::invalid_argument("Unmapped older pitch choices");
        std::memcpy(pitch_choices_.data(), host_.Pointer(bindings_.pitch_table), sizeof(pitch_choices_));
        return pitch_choices_;
    }
    uint32_t Read(uint32_t address) { return host_.ReadWord(address); }
    void Write(uint32_t address, uint32_t value) { host_.WriteWord(address, value); }

    uint32_t Allocate(uint32_t bytes, uint32_t low, uint32_t high, uint32_t alignment, uint32_t protection) {
        if (protection != 0x404) throw std::invalid_argument("Unsupported older framebuffer protection");
        return mem::AllocContiguous(bytes, low, high, alignment);
    }
    void Free(uint32_t allocation) { mem::FreeContiguous(allocation); }

    void SetTile(uint32_t slot, const std::array<uint32_t, 6>& record) { host_.SetTile(slot, record); }
    uint32_t ReservePush(uint32_t device) {
        if (device != bindings_.device) throw std::invalid_argument("Unknown older framebuffer push device");
        return host_.ReservePush();
    }
};

// The original construction order publishes both CPU aliases before allocating
// the framebuffer. On allocation failure, drop the tile owners and free the
// partial set before releasing the source fence storage.
template<class Host>
uint32_t CreateDevice3925(Host& host, const DeviceCreateBindings3925& bindings,
                          DeviceStartupStorage3925 storage, uint32_t behavior,
                          uint32_t parameters, uint32_t output) {
    constexpr uint32_t not_available = 0x8876086a;
    if (!bindings.ValidLayout())
        throw std::invalid_argument("Older native device CPU contract is unavailable");

    std::array<uint32_t, 13> present;
    {
        auto lease = host.AcquireBacking();
        if (!lease.Contains(parameters, sizeof(present)) ||
            !lease.Contains(bindings.device, bindings.device_bytes))
            throw std::invalid_argument("Unmapped older native device inputs");
        std::memcpy(present.data(), host.Pointer(parameters), sizeof(present));
    }
    const std::lock_guard lock(host.GraphicsMutex());
    if (!host.EnsureRenderer(present[0], present[1])) return not_available;

    host.ReleasePresentation();
    host.ReleaseSourceFences();
    host.InvalidateProjection();
    auto* device = static_cast<uint8_t*>(host.Pointer(bindings.device));
    std::memset(device, 0, bindings.device_bytes);
    xdk::InitializeGamma3925({device, bindings.device_bytes});
    host.WriteWord(bindings.publication, bindings.device);
    host.WriteWord(bindings.shadow_publication, bindings.device);
    host.WriteWord(bindings.device + 0x408, 1);
    host.WriteWord(bindings.device + 12, behavior & 0x10);

    storage.width = present[0];
    storage.height = present[1];
    storage.scanout_format = xdk::LinearPixelFormat3925(present[2]);
    host.ResetDrawState();
    host.SelectGpuWork();
    host.InitializePushAndSourceFences();

    DeviceFramebufferIo3925 io(host, bindings);
    if (const auto result = xdk::InitializeFramebuffer3925(bindings.device, bindings.render_states, present, io)) {
        xdk::ReleaseFramebufferStorage3925(bindings.device, io);
        host.ReleaseSourceFences();
        return result;
    }

    using Layout = xdk::FramebufferLayout3925;
    storage.color_count = host.ReadWord(bindings.device + Layout::buffer_count);
    for (unsigned n = 0; n < storage.color_count; ++n)
        storage.colors[n] = bindings.device + Layout::colors + n * 24;
    storage.depth = host.ReadWord(bindings.device + Layout::depth_allocation) ? bindings.device + Layout::depth : 0;
    storage.mode.Publish(storage.width, storage.height, storage.scanout_format);
    const auto pitch = ((host.ReadWord(bindings.device + Layout::colors + 24 + 16) >> 24) + 1) * 64;
    host.ConfigureDisplay(bindings.device + xdk::PresentationLayout3925::miniport, present, pitch);
    host.InitializeDefaultTargets(storage.colors[0], storage.depth);
    host.InitializePresentation();
    host.StartRefresh();
    if (output) host.WriteWord(output, bindings.device);
    host.ReportCreated(storage.width, storage.height, present[2], storage.color_count, storage.depth != 0);
    return 0;
}

} // namespace temp_recomp
