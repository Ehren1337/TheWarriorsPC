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
// Indexed source reuse policy carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "inline_indexed_inputs.h"
#include "../../profiling/native_trace.h"
#include "../../render/geometry_source_census.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace xdk {

// Keep source observer events and FP requirements on the original route.
template<class ObservingInput, class ReportTyped>
std::optional<InlineVertexInputs::Plan> SelectIndexedDrawLayout(
    const InlineVertexInputs::Plan& plan, ObservingInput&& observing_input, ReportTyped&& report_typed) {
    std::optional<InlineVertexInputs::Plan> selected;
    const auto fp = _mm_getcsr();
    if (temp_recomp::PackedVertexRowsEnabled() && temp_recomp::NativeVertexFetchEnabled() &&
        !(fp & 0x6000u) && (fp & 0x1f80u) == 0x1f80u)
        selected = plan.PackedRows();
    if (!selected && CompleteTypedVertexRowsEnabled() && !observing_input()) {
        selected = plan.TypedRows();
        if (selected) report_typed();
    }
    if (!selected && CoalescedIndexedStreamsEnabled()) selected.emplace(plan.Coalesced());
    return selected;
}

struct IndexedSourceInput {
    const InlineVertexInputs::Plan& plan;
    const IndexedAttributeCarryover& current;
    std::span<const uint16_t> indices;
    uint32_t primitive;
    uint16_t minimum_index;
    uint32_t layout_policy;
};

struct IndexedInputCapture {
    bool assembled = false;
    std::shared_ptr<const temp_recomp::GeometryRecord> core;
    bool publish_core = false;
};

template<class Source, class Assemble>
bool ObserveIndexedAssembly(const IndexedSourceInput& input, const gpu::Assembled& mesh,
                            Source&& source, Assemble&& assemble) {
    // The census still executes assembly and retains ranked metadata only.
    static temp_recomp::GeometrySourceCensus versions;
    const auto& plan = input.plan;
    std::vector<uint32_t> key;
    key.reserve(160);
    key.push_back(input.primitive);
    key.push_back(plan.used);
    key.push_back(plan.constants);
    key.push_back(_mm_getcsr() & 0xffc0u);
    uint64_t first = UINT64_MAX, last = 0;
    for (unsigned slot = 0; slot < 16; ++slot) {
        const auto& span = plan.spans[slot];
        const auto& attribute = plan.layout.inputs[slot];
        key.push_back(span.physical);
        key.push_back(span.stride);
        key.push_back(span.bytes);
        key.push_back(uint32_t(attribute.type));
        if (span.stride) {
            const auto begin = uint64_t(span.physical) + uint64_t(input.minimum_index) * span.stride;
            first = std::min(first, begin);
            last = std::max(last, begin + span.bytes);
        }
        if (plan.constants >> slot & 1)
            for (float value : input.current.Value(slot)) key.push_back(std::bit_cast<uint32_t>(value));
    }
    const auto extent = last > first ? last - first : 0;
    const void* bytes = extent && extent <= (8u << 20) ? source(uint32_t(first), uint32_t(extent)) : nullptr;
    bool assembled = false;
    uint64_t ns = 0;
    const bool repeated = versions.Observe(key, input.indices, bytes, extent, [&] {
        const auto begin = std::chrono::steady_clock::now();
        assembled = assemble();
        ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - begin).count());
    });
    uint64_t output_bytes = 0;
    for (unsigned i = 0; i < mesh.buffer_count; ++i) output_bytes += mesh.buffers[i].bytes;
    temp_recomp::GeometrySourceCensus::Cost(repeated, ns, output_bytes);
    return assembled;
}

// Source resolves a complete proven span. Caller holds the original backing
// lease while the native assembler and immutable snapshot read those bytes.
template<class Source, class Assemble>
IndexedInputCapture CaptureIndexedSourceInputs(
    const IndexedSourceInput& input, const gpu::State& snapshot, const InlineVertexInputs::Plan& draw_plan,
    IndexedAttributeCarryover& next, gpu::Assembled& mesh, bool producer_upload, bool census,
    Source&& source, Assemble&& assemble) {
    using Cache = temp_recomp::GeometrySourceCache;
    const bool producer_reuse = Cache::ProducerEnabled() && producer_upload &&
        gpu::UsesNativeGeometryUpload(snapshot, draw_plan.layout);
    const bool reuse = (Cache::Enabled() || producer_reuse) && temp_recomp::GeometryInputFpScope::Reusable();
    if (!reuse) {
        const bool assembled = census ? ObserveIndexedAssembly(input, mesh, source, assemble) : assemble();
        return {assembled, {}, false};
    }
    if (census) throw std::invalid_argument("Geometry reuse and assembly-only census are mutually exclusive");
    const IndexedGeometryIdentity identity(input.plan, input.current, input.primitive, input.minimum_index,
                                            input.layout_policy);
    const void* bytes = identity.bytes ? source(identity.first, identity.bytes) : nullptr;
    auto& cache = IndexedGeometryCache();
    if (auto hit = cache.Find(identity.Key(), input.indices, bytes, identity.bytes)) {
        for (unsigned slot = 0; slot < 16; ++slot)
            if (hit.effects->written >> slot & 1) next.Set(slot, hit.effects->values[slot]);
        _mm_setcsr(_mm_getcsr() | hit.effects->fp_flags);
        return {true, std::move(hit.geometry), true};
    }

    IndexedInputCapture captured;
    temp_recomp::GeometryInputEffects effects;
    // A raw assembled layout can still borrow. Observe the immutable copy
    // together with the assembler and last submitted attribute reads.
    auto proof = temp_recomp::CaptureHostSourceVersion(bytes, identity.bytes, [&] {
        temp_recomp::GeometryInputFpScope fp;
        captured.assembled = assemble();
        if (captured.assembled) {
            TEMP_XBE_ZONE("Native indexed immutable capture");
            captured.core = temp_recomp::CaptureGeometryForResidency(std::move(mesh), 8u << 20);
        }
        for (unsigned slot = 0; slot < 16; ++slot) {
            if (input.plan.spans[slot].stride) {
                effects.written |= uint16_t(1u << slot);
                effects.values[slot] = next.Value(slot);
            }
        }
        effects.fp_flags = fp.Finish();
    });
    if (captured.assembled) {
        if (producer_reuse && !captured.core->Resource())
            throw std::logic_error("Producer reuse classification diverged from assembly");
        captured.publish_core = cache.Store(identity.Key(), input.indices, bytes, identity.bytes,
                                             std::move(proof), captured.core, effects);
    }
    return captured;
}

} // namespace xdk

