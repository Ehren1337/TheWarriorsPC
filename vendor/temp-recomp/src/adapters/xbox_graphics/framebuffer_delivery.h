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
// Carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "framebuffer.h"
#include "../../render/completion_delivery.h"
#include "../../render/native_graphics_backend.h"

namespace xdk {

struct FramebufferMemoryBounds {
    uint32_t physical_bytes, kernel_bytes;
};

template<class Host>
gpu::Surface CaptureFramebuffer(uint32_t physical, FramebufferMode::Snapshot mode,
                                FramebufferMemoryBounds bounds, Host& host) {
    auto backing = host.AcquireBacking();
    auto description = DescribeFramebuffer(physical, mode.width, mode.height, mode.format,
        bounds.physical_bytes, bounds.kernel_bytes, [&](uint32_t at, uint32_t bytes) {
            return backing.Contains(host.VirtualAddress(at), bytes);
        });
    description.data = host.VirtualAddress(description.data);
    return host.CaptureColor(description);
}

template<class Host>
void DeliverFramebufferOffset(uint32_t physical, FramebufferMemoryBounds bounds, Host& host) {
    if (const auto* delivery = temp_recomp::CurrentCompletionDelivery()) {
        auto* backend = delivery->backend;
        if (!backend || (delivery->source_presentation ? !backend->SupportsSourcePresentation()
                                                       : !backend->SupportsCompletionPresentation()))
            throw std::logic_error("Callback framebuffer presentation has the wrong backend owner");
        if (!host.NativePacingEnabled())
            throw std::logic_error("Callback framebuffer presentation requires native display pacing");

        // Keep the caller's captured buffer alive through completion delivery.
        // Capture releases the guest allocator lock before any display wait.
        const auto front = CaptureFramebuffer(physical, host.ReadCompletionMode(), bounds, host);
        host.SplashFirstFrame();
        if (delivery->source_presentation)
            backend->PresentSourceFromCompletion(front, delivery->marker, delivery->gamma);
        else
            backend->PresentFromCompletion(front, delivery->marker);
        host.MarkPresented();
        // A title started from another image (a demo launcher, for one) opens its window after two frames,
        // as the ordinary path below does. The frame shown here is already complete on the GPU.
        if (host.HandingOver() && host.PresentCount() >= 2) host.FinishCompletedHandover();
        return;
    }

    [[maybe_unused]] const auto lock = host.LockGraphics();
    const auto* backend = host.Backend();
    if (!backend || !backend->SupportsHostSurfaceTargets())
        throw std::logic_error("Required native framebuffer presentation unavailable");

    const auto front = CaptureFramebuffer(physical, host.ReadMode(), bounds, host);
    host.SplashFirstFrame();
    if (host.HandingOver() && host.PresentCount() >= 2) host.FinishHandover();
    if (!host.NativePacingEnabled()) host.Pace();
    host.Backend()->Present(front);
    host.MarkPresented();
    host.TracePresented(physical, front);
}

} // namespace xdk

