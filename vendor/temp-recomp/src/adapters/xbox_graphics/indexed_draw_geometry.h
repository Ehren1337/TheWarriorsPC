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
// Indexed draw ownership carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "inline_indexed_inputs.h"
#include "inline_texture.h"
#include "../../render/native_graphics_backend.h"
#include "../../render/queued_producer_geometry.h"
#include "../../render/recorded_state_snapshot.h"
#include "../../render/vertex_input_census.h"
#include "../../profiling/native_trace.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>

namespace xdk {

// The producer keeps the already validated physical spans under a backing
// lease until geometry and its dependencies have been captured.
template<class Pointer>
void PrepareIndexedAssembly(gpu::State& snapshot, const InlineVertexInputs::Plan& draw_plan,
                            const IndexedAttributeCarryover& current, bool direct_layout,
                            Pointer&& pointer) {
    // Only synchronous assembly needs the raw layout. The selected
    // program stays immutable and queued geometry owns its input description.
    if (!direct_layout) {
        auto shader = std::make_shared<gpu::VertexShader>(*snapshot.vs);
        shader->native_layout = gpu::CreateVertexLayout(draw_plan.layout);
        snapshot.vs = std::move(shader);
    }
    snapshot.streams = {};
    snapshot.base_vertex = 0;
    snapshot.index_buffer = snapshot.index_data = 0;
    temp_recomp::VisitNativeVertexSlots(draw_plan.source_slots, [&](unsigned slot) {
        const auto& span = draw_plan.spans[slot];
        snapshot.streams[slot] = {0, span.stride, pointer(span.physical), nullptr};
    });
    temp_recomp::VisitNativeVertexSlots(draw_plan.constants, [&](unsigned slot) {
        snapshot.streams[slot] = {0, 0, reinterpret_cast<const uint8_t*>(current.Value(slot).data()), nullptr};
    });
}

// Capture the last submitted index. Raster order and the highest index can
// differ from source execution order.
template<class Pointer>
void CaptureIndexedCarryover(const InlineVertexInputs::Plan& plan, uint16_t last_index,
                             IndexedAttributeCarryover& next, Pointer&& pointer) {
    temp_recomp::VisitNativeVertexSlots(plan.source_slots, [&](unsigned slot) {
        const auto type = plan.layout.inputs[slot].type;
        const auto& span = plan.spans[slot];
        const auto at = uint64_t(span.physical) + uint64_t(last_index) * span.stride;
        next.Set(slot, gpu::DecodeVertexAttribute(type, {pointer(uint32_t(at)), gpu::StorageOf(type).bytes}));
    });
}

struct IndexedSourceMemory {
    uint32_t first_physical, physical_bytes, cached_alias;
    bool whole_window_mapped;
    bool defer_physical_reads;
};

// The memory adapters hold the original lease throughout source validation.
template<class Read, class Physical, class Require, class Contains>
InlineVertexInputs::Plan DescribeIndexedDraw(
    const InlineVertexInputs& inputs, const InlineIndexBatch& batch, const gpu::PreparedIndexRange16& range,
    const gpu::State& state, const IndexedAttributeCarryover& current, IndexedSourceMemory memory,
    Read&& read, Physical&& physical, Require&& require, Contains&& contains) {
    TEMP_XBE_ZONE("Native indexed plan validation");
    const auto base = batch.VertexBase();
    return inputs.Describe(state, base + range.Minimum(), base + range.Maximum(), memory.first_physical,
        memory.physical_bytes,
        [&](uint32_t at) { require(at, 4); return read(at); }, physical,
        [&](uint32_t at, uint32_t n) { require(at, n); return contains(at, n); },
        [&](uint32_t physical_at, uint32_t n) {
            const auto at = memory.cached_alias | physical_at;
            if (!memory.defer_physical_reads) require(at, n);
            return memory.whole_window_mapped || contains(at, n);
        },
        current.Known(), base, batch.Arrays());
}

struct IndexedAssemblyInputs {
    const InlineVertexInputs::Plan& source;
    const InlineVertexInputs::Plan& draw;
    const gpu::PreparedIndexRange16& indices;
    uint32_t primitive;
    uint16_t last_index;
    bool direct_layout;
};

// Keep carryover and vertex assembly inside the same source observation.
// Texture capture and queue submission happen later.
template<class Pointer, class TraceRetained>
bool AssembleIndexedDrawInputs(
    const IndexedAssemblyInputs& input, const gpu::State& snapshot, IndexedAttributeCarryover& next,
    gpu::Assembled& mesh, gpu::VertexMemoryResolver resolver, gpu::Backend* uploads, bool diagnostics,
    Pointer&& pointer, TraceRetained&& trace_retained) {
    TEMP_XBE_ZONE("Native indexed input assembly");
    const bool census = diagnostics && temp_recomp::VertexInputCensus::Enabled();
    if (census) temp_recomp::VertexInputCensus::ResetRefusal();
    const auto start = census ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (input.source.constants) trace_retained();
    CaptureIndexedCarryover(input.source, input.last_index, next, pointer);
    const auto assemble = [&](const gpu::VertexLayout& layout) {
        return gpu::AssembleNativeIndexed(resolver, snapshot, layout, input.primitive, input.indices, mesh, uploads, nullptr);
    };
    bool assembled;
    if (input.direct_layout) {
        const gpu::VertexLayout layout(input.draw.layout);
        assembled = assemble(layout);
    } else {
        assembled = assemble(*snapshot.vs->native_layout);
    }
    if (!assembled) {
        if (input.indices.Count() < (input.primitive == 1 ? 1u : input.primitive <= 4 ? 2u : 3u)) return false;
        throw std::invalid_argument("Source indexed native assembly failed");
    }
    if (census) {
        bool all22 = !input.source.constants, any = false;
        for (const auto& span : input.source.spans) {
            if (span.stride) {
                any = true;
                all22 &= span.stride == 22;
            }
        }
        const unsigned bucket = mesh.vertices.empty() ? 0u : all22 && any ? 2u : 1u;
        uint64_t bytes = 0;
        for (unsigned i = 0; i < mesh.buffer_count; ++i) bytes += mesh.buffers[i].bytes;
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count();
        temp_recomp::VertexInputCensus::Add(bucket, uint64_t(ns), mesh.vertex_count, bytes);
    }
    return true;
}


inline std::shared_ptr<const temp_recomp::GeometryRecord> AttachPreparedIndexedTextures(
    std::shared_ptr<const temp_recomp::GeometryRecord> geometry, const InlineTextureOwners& textures) {
    std::array<temp_recomp::GeometryRecord::SharedPayload, 8> payloads{};
    size_t length = 0;
    payloads[length++] = geometry->SharedPayloads().front();
    const auto attach = [&](const auto& owner, size_t bytes) {
        if (std::none_of(payloads.begin(), payloads.begin() + length,
                         [&](const auto& row) { return row.owner == owner; })) {
            if (length == payloads.size()) return false;
            payloads[length++] = {owner, bytes};
        }
        return true;
    };
    for (unsigned stage = 0; stage < 4; ++stage) {
        const auto& image = textures.images[stage];
        const auto& palette = textures.palettes[stage];
        if ((image && !attach(image, image->RetainedBytes())) ||
            (palette && !attach(palette, size_t(palette->View().count) * 4)))
            return {};
    }
    try {
        return temp_recomp::GeometryRecord::CaptureResource(geometry->Resource(),
            temp_recomp::GeometryRecord::DefaultLimit, {}, textures.bytes + payloads[0].bytes,
            std::span(payloads).first(length));
    } catch (const std::bad_alloc&) {
        return {};
    } catch (const std::length_error&) {
        return {};
    }
}

// Optional producer-specific upload admission runs first in the binding.
// The SDK then tries the queue's existing page owner and the immutable
// resource, cached-core, or CPU snapshot paths in their original order.
template<class AllowQueueBorrow>
std::shared_ptr<const temp_recomp::GeometryRecord> CaptureIndexedDrawGeometry(
    gpu::Backend& backend, gpu::Assembled& mesh, std::shared_ptr<const temp_recomp::GeometryRecord>& core,
    bool publish_core, size_t texture_bytes, std::span<const temp_recomp::GeometryRecord::SharedPayload> payloads,
    bool transfer, AllowQueueBorrow&& allow_queue_borrow) {
    using Geometry = temp_recomp::GeometryRecord;
    if (!core && allow_queue_borrow()) {
        if (auto* queue = dynamic_cast<temp_recomp::ProducerGeometryQueue*>(&backend))
            if (auto geometry = queue->CaptureBorrowedGeometry(mesh, texture_bytes, payloads))
                return geometry;
    }
    if (mesh.upload_resource) {
        const size_t budget = (8u << 20) + sizeof(Geometry) + mesh.upload_resource->MetadataBytes() + texture_bytes;
        return Geometry::CaptureResource(std::move(mesh.upload_resource), budget, nullptr, texture_bytes, payloads);
    }
    if (core)
        return Geometry::CaptureDependencies(std::move(core), (8u << 20) + sizeof(Geometry) + texture_bytes,
                                             nullptr, texture_bytes, payloads, publish_core);
    if (transfer)
        return Geometry::CaptureCpu(std::move(mesh), (8u << 20) + texture_bytes, nullptr, texture_bytes, payloads);
    return Geometry::CaptureCpu(mesh, (8u << 20) + texture_bytes, nullptr, texture_bytes, payloads);
}

// Call after leaving all source backing leases. Recorded state contains only
// the snapshot and the immutable geometry, so the queue can wait safely.
inline void PublishIndexedDrawGeometry(gpu::Backend& backend, gpu::RecordedStateSnapshot& publication,
                                       uint32_t count, std::shared_ptr<const temp_recomp::GeometryRecord> geometry) {
    publication.PrepareOwnedGeometryPublication();
    backend.DrawRecordedSnapshot(publication, count, std::move(geometry));
}

} // namespace xdk

