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
// Carried forward from the project's bundled runtime/xdk/d3d8.cpp.
#pragma once

#include "framebuffer_ownership.h"
#include "source_fence_storage.h"
#include "../../render/xbox_texture_memory.h"
#include "../../runtime/device_release_5849.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <new>
#include <utility>

namespace temp_recomp {

struct DevicePresentation5849 {
    uint32_t width, height, format, back_buffers, auto_depth, depth_format, interval;
};

struct DeviceStartupStorage5849 {
    DeviceRelease5849& lifetime;
    FramebufferOwnership& framebuffers;
    std::array<uint32_t, 3>& colors;
    uint32_t& depth;
    uint32_t& color_count;
    uint32_t& scratch;
    uint32_t& scratch_size;
    uint32_t& walk;
    uint32_t initial_scratch_bytes;
};

// The framebuffer transaction owns the pixels and header until Adopt accepts
// both allocations. After adoption, a failed creation rolls back the whole set.
template<class Write>
uint32_t AllocateDeviceFramebuffer5849(FramebufferOwnership& framebuffers, Write write,
                                       uint32_t width, uint32_t height, uint32_t format,
                                       uint32_t bytes_per_pixel, bool depth, bool bound) {
    const uint32_t pitch = (width * bytes_per_pixel + 63) & ~63u;
    const uint32_t data = mem::AllocContiguous(pitch * height, 0, UINT32_MAX, mem::kPage);
    uint32_t header = 0;
    try {
        if (!data) throw std::bad_alloc();
        header = mem::AllocSystem(24);
        if (!header) throw std::bad_alloc();
        framebuffers.Adopt(header, data, pitch * height, depth);
    } catch (...) {
        if (header) mem::FreeSystem(header);
        if (data) mem::FreeContiguous(data);
        throw;
    }
    write(header, bound ? 0x000d0001 : 0x00050001);
    write(header + 4, mem::PhysicalFromVirtual(data));
    write(header + 8, 0);
    write(header + 12, 0x00010021 | (format << 8));  // DMA A, 2D, one level.
    write(header + 16, (width - 1) | (height - 1) << 12 | (pitch / 64 - 1) << 24);
    write(header + 20, 0);
    return header;
}

// The Xbox adapter resolves the guest addresses and performs the original
// source initialization. The SDK owns allocations, publication and rollback.
template<class Host>
uint32_t CreateDevice5849(Host& host, DeviceStartupStorage5849 storage,
                          std::unique_lock<temp_recomp::GuestRecursiveMutex>& graphics_lock,
                          uint32_t parameters, uint32_t output) {
    constexpr uint32_t invalid_call = 0x8876086c;
    constexpr uint32_t out_of_memory = 0x8007000e;
    constexpr uint32_t not_available = 0x8876086a;
    const auto fail = [&](uint32_t result) {
        if (output) Host::WriteWord(output, 0);
        return result;
    };
    if (storage.lifetime.Retiring()) return fail(not_available);
    if (!storage.lifetime.Empty()) throw std::logic_error("Previous native device has not retired");

    DevicePresentation5849 present{
        Host::ReadWord(parameters), Host::ReadWord(parameters + 4), Host::ReadWord(parameters + 8),
        std::max(Host::ReadWord(parameters + 12), 1u), Host::ReadWord(parameters + 0x20),
        Host::ReadWord(parameters + 0x24), Host::ReadWord(parameters + 0x30)
    };
    if (!present.width) present.width = 640;
    if (!present.height) present.height = 480;
    if (present.width > 4096 || present.height > 4096) return fail(invalid_call);

    const uint32_t format = gpu::LinearColorFormat(present.format);
    const uint32_t color_count = 1 + std::min(present.back_buffers, 2u);
    std::array<uint32_t, 3> colors{};
    uint32_t depth = 0;
    struct Pending {
        uint32_t scratch = 0;
        PendingSourceFenceStorage source_fences;
        ~Pending() {
            if (scratch) mem::FreeContiguous(scratch);
        }
    } pending;
    bool device_storage_initialized = false;
    bool starting_refresh = false;

    try {
        if (!storage.scratch) {
            pending.scratch = mem::AllocContiguous(storage.initial_scratch_bytes, 0, UINT32_MAX, mem::kPage);
            if (!pending.scratch) return fail(out_of_memory);
        }
        for (uint32_t i = 0; i < color_count; ++i)
            colors[i] = AllocateDeviceFramebuffer5849(storage.framebuffers, Host::WriteWord,
                present.width, present.height, format, 4, false, i == 1);
        if (present.auto_depth) {
            const uint32_t depth_format = gpu::LinearDepthFormat(present.depth_format);
            const uint32_t bytes_per_pixel = depth_format == 0x30 || depth_format == 0x31 ? 2 : 4;
            depth = AllocateDeviceFramebuffer5849(storage.framebuffers, Host::WriteWord,
                present.width, present.height, depth_format, bytes_per_pixel, true, true);
        }
        if (!pending.source_fences.Allocate(Host::FenceLayout())) throw std::bad_alloc();
        if (!Host::EnsureRenderer(present.width, present.height)) {
            storage.framebuffers.AbortUnpublished();
            return fail(not_available);
        }

        Host::PrepareFrame(present, parameters, format);
        storage.colors = colors;
        storage.depth = depth;
        storage.color_count = color_count;
        std::memset(Host::DeviceBytes(), 0, Host::release_layout.bytes);
        device_storage_initialized = true;
        if (pending.scratch) {
            storage.scratch = std::exchange(pending.scratch, 0);
            storage.scratch_size = storage.initial_scratch_bytes;
        }
        Host::ResetPush();
        storage.framebuffers.Publish();
        storage.lifetime.Publish(Host::release_layout, Host::device, Host::WriteWord);
        Host::WriteWord(Host::publication, Host::device);
        // The published generation must own these references even if the
        // remaining initialization fails before its first state update.
        Host::PublishBindings();
        for (uint32_t i = 0; i < storage.color_count; ++i)
            Host::RestoreTarget(storage.colors[i], false);
        Host::RestoreTarget(storage.depth, true);
        host.Initialize(present, pending.source_fences, starting_refresh);
    } catch (...) {
        const auto failure = std::current_exception();
        if (output) Host::WriteWord(output, 0);
        if (storage.lifetime.Published()) {
            if (Host::ReadWord(Host::device + Host::release_layout.reference) != 1)
                throw std::logic_error("Failed device publication acquired a guest reference");
            storage.lifetime.BeginRelease(graphics_lock, Host::release_layout, Host::device,
                Host::publication, Host::ReadWord, Host::WriteWord);
            host.FinishRetirement(graphics_lock);
        } else {
            storage.framebuffers.AbortUnpublished();
            if (device_storage_initialized) {
                storage.colors.fill(0);
                storage.depth = storage.color_count = 0;
                Host::RetireRenderer();
                if (storage.scratch) mem::FreeContiguous(storage.scratch);
                storage.scratch = storage.scratch_size = storage.walk = 0;
                std::memset(Host::DeviceBytes(), 0, Host::release_layout.bytes);
            }
        }
        try {
            std::rethrow_exception(failure);
        } catch (const std::bad_alloc&) {
            return out_of_memory;
        } catch (const std::runtime_error& error) {
            if (!starting_refresh) throw;
            Host::ReportRefreshFailure(error);
            return not_available;
        }
    }
    if (output) Host::WriteWord(output, Host::device);
    return 0;
}

} // namespace temp_recomp
