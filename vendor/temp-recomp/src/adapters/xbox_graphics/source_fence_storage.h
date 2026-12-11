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

#include "../../render/native_source_fence_layout.h"
#include "../../runtime/guest_memory.h"

namespace temp_recomp {

// Keep the report and ring storage private until the device adopts them.
struct PendingSourceFenceStorage {
    static constexpr uint32_t ReportBytes = 0x60;
    static constexpr uint32_t SegmentBytes = 64 * 12;  // 5849 segments have 8 bytes, 4134 segments 12
    uint32_t report = 0;
    uint32_t segments = 0;

    PendingSourceFenceStorage() = default;
    PendingSourceFenceStorage(const PendingSourceFenceStorage&) = delete;
    PendingSourceFenceStorage& operator=(const PendingSourceFenceStorage&) = delete;

    ~PendingSourceFenceStorage() {
        if (segments) mem::FreeSystem(segments);
        if (report) mem::FreeContiguous(report);
    }

    bool Allocate(const xdk::SourceFenceCpuLayout& layout) {
        report = mem::AllocContiguous(ReportBytes, 0, UINT32_MAX, mem::kPage);
        if (!report) return false;
        if (layout.embedded_rings) return true;
        segments = mem::AllocSystem(SegmentBytes, 16);
        return segments != 0;
    }
};

} // namespace temp_recomp
