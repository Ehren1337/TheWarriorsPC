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
// Source submission policy carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "../../render/uniform_record.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace xdk {

enum class SourcePacketBoundary : uint8_t {
    Ordinary,
    Callback,
    Presentation3925,
    Fence,
    VisibilityBegin,
    VisibilityEnd,
    Uniform,
};

constexpr bool IsSourcePresentationEnvelope3925(uint32_t header) noexcept {
    return header == 0x41d8c || header == 0x4012c || header == 0x40110;
}

// presentation: the library submits its flips with software methods the walker consumes. short_fence: its fence
// packet starts with the semaphore offset instead of a command callback.
constexpr SourcePacketBoundary ClassifySourcePacketBoundary(uint32_t header, bool presentation,
                                                            bool short_fence) noexcept {
    using Boundary = SourcePacketBoundary;
    if (presentation && IsSourcePresentationEnvelope3925(header)) return Boundary::Presentation3925;
    switch (header) {
    case 0x81d8c: return Boundary::Callback;
    case 0x4a310: return Boundary::Fence;
    case 0x41d70: return short_fence ? Boundary::Fence : Boundary::Ordinary;
    case 0x817c8: return Boundary::VisibilityBegin;
    case 0x817cc: return Boundary::VisibilityEnd;
    case TEMP_UNIFORM_RECORD_KIND: return Boundary::Uniform;
    default: return Boundary::Ordinary;
    }
}

template<class Batched, class Owned, class DrainLocal, class DrainAll>
void DrainAtSourcePacketBoundary(SourcePacketBoundary boundary, bool close_before_drain,
                                Batched batched, Owned owned, DrainLocal drain_local, DrainAll drain_all) {
    using Boundary = SourcePacketBoundary;
    const bool ordered_result = boundary == Boundary::Fence || boundary == Boundary::VisibilityBegin ||
                                boundary == Boundary::VisibilityEnd;
    if (boundary == Boundary::Ordinary) return;
    if (ordered_result && (close_before_drain || batched())) return;

    const char* reason = "uniform boundary";
    switch (boundary) {
    case Boundary::Callback: reason = "inline callback boundary"; break;
    case Boundary::Fence: reason = "source fence boundary"; break;
    case Boundary::VisibilityBegin: reason = "visibility begin boundary"; break;
    case Boundary::VisibilityEnd: reason = "visibility end boundary"; break;
    default: break;
    }

    // Evaluate the owned-return policy at every original drain boundary.
    if (owned() && ordered_result) drain_local(reason);
    else drain_all(reason);
}

template<class Callback, class Fence, class Visibility, class ReturnCopy>
uint32_t TrySourceCommandEnvelope(uint32_t header, Callback callback, Fence fence,
                                  Visibility visibility, ReturnCopy return_copy) {
    switch (header) {
    case 0x81d8c:
    case 0x4a310:
    case 0x41d70:
    case 0x817c8:
    case 0x817cc:
    case 0x40110:
    case 0x86308:
        break;
    default:
        return 0;
    }
    // A failed probe can publish dependencies. Each reader sees the live
    // header, and the first successful reader consumes the envelope.
    if (const uint32_t words = callback()) return words;
    if (const uint32_t words = fence()) return words;
    if (const uint32_t words = visibility()) return words;
    return return_copy();
}

// The caller already bounds the header by PUT and holds the backing lease.
template<class Contains>
uint32_t RoutedCommandEnvelopeEnd(uint32_t at, uint32_t end, Contains contains) {
    if (!contains(at, 4)) throw std::invalid_argument("Unmapped external native command header");
    uint32_t bytes = std::min<uint32_t>(32, end - at);
    while (bytes > 4 && !contains(at, bytes)) bytes -= 4;
    return at + bytes;
}

} // namespace xdk

