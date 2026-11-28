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
// Adapted from the project's modified XboxXBERecomp queue polling runtime.
#pragma once

#include "core/log.h"
#include "core/profile.h"
#include "critical_progress.h"
#include "idle_queue_shape.h"
#include "xbe_poll_reader.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace temp_recomp {

inline bool NativeIdleQueueWaitEnabled() {
    static const bool enabled = [] {
        const char* raw = std::getenv("TEMP_RECOMP_IDLE_QUEUE_WAIT");
        const std::string_view value = raw ? raw : "";
        if (value.empty() || value == "1") return true;
        if (value == "0") return false;
        throw std::invalid_argument("TEMP_RECOMP_IDLE_QUEUE_WAIT must be 0 or 1");
    }();
    return enabled;
}

// Host supplies the current guest's range, word, event, and critical-section
// operations. Shared progress owns registration, the deadline, and the park.
template<class Host>
bool TryNativeIdleQueueWait(uint32_t sp, uint32_t bp, uint32_t critical,
                            const xbe::RuntimeImage* image, CriticalProgress& progress) {
    if (bp < 20 || sp != bp - 20 || !Host::ValidRange(sp, 24) || !image) return false;

    // Cache recognition, including refusals, for one caller per thread.
    struct CachedIdle {
        const xbe::RuntimeImage* image = nullptr;
        const uint8_t* data = nullptr;
        uint32_t caller = 0;
        std::optional<IdleQueueShape> shape;
    };
    static thread_local CachedIdle cached;
    const auto caller = Host::ReadWord(sp);
    const auto* data = image->RawIdentity();
    if (cached.image != image || cached.data != data || cached.caller != caller) {
        XbePollReader reader(*image);
        cached = {image, data, caller, RecognizeIdleQueue(caller, reader)};
    }
    if (!cached.shape) return false;
    const auto shape = *cached.shape;
    const auto owner = Host::ReadWord(bp - 12);
    const auto extent = std::max(uint64_t(shape.head) + 8, uint64_t(shape.running) + 4);
    if (!owner || (owner & 3) || extent > UINT32_MAX ||
        uint64_t(owner) + extent > uint64_t(UINT32_MAX) + 1 ||
        !Host::ValidRange(owner, uint32_t(extent)) || critical != owner + shape.critical ||
        Host::ReadWord(sp + 4) != critical)
        throw std::runtime_error("Recognized idle queue violated owner/critical frame");

    // An invalid handle must reach the original event poll and its error path.
    if (!Host::IsEvent(Host::ReadWord(owner + shape.event))) return false;

    TEMP_XBE_ZONE("Native idle queue wait");
    Host::Suspend();
    // Read readiness only after registration. The original stop check and
    // event poll still execute once the guest continues after this deadline.
    progress.Wait<typename Host::Park>(critical, std::chrono::steady_clock::now() + std::chrono::milliseconds(1), [&] {
        if (!Host::ReadWord(owner + shape.running)) return true;
        if (!Host::TryEnter(critical)) return false;
        typename Host::Guard guard{critical};
        if (Host::ReadWord(critical + 0x14) != 1)
            throw std::runtime_error("Recognized idle queue retained recursive ownership");
        return Host::ReadWord(owner + shape.head) != owner + shape.head;
    });
    Host::Suspend();

    static thread_local bool reported = false;
    if (!reported) {
        reported = true;
        LOGR("native idle queue wait: structurally verified empty arm,1ms deadline,original event/queue checks retained");
    }
    return true;
}

} // namespace temp_recomp
