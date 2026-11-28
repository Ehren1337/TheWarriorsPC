#pragma once

#include "indexed_writer_collection.h"
#include "../render/native_graphics_backend.h"
#include "../render/native_geometry/record.h"
#include "ordered_geometry_reservation.h"

#include <dxgiformat.h>

namespace temp_recomp {

// Bridges checked raw indexed input to the existing renderer-owned upload.
// Both paths perform the normal input assembly and last-index state update.
// Only the immutable copy is shared, and only within the originating render.
class IndexedSharedUpload {
    using Record = std::shared_ptr<const GeometryRecord>;
    Record root_;
    std::shared_ptr<const std::vector<uint8_t>> bytes_;
    mem::BackingMapToken mapping_;
    uint32_t first_word_ = 0, minimum_ = 0, maximum_ = 0;

public:
    template<class AllowRead>
    static Record TryDraw(IndexedWriterCollection& collection, size_t entry, const mem::BackingLease& lease,
        gpu::Backend& backend, const gpu::Assembled& mesh, const gpu::PreparedIndexRange16& range,
        std::span<const GeometryRecord::SharedPayload> dependencies, size_t dependency_bytes,
        AllowRead&& allow_read) {
        if (!collection.shared_upload_enabled_ || dependencies.size() >= 8 || entry >= collection.entries_.size()) return {};
        auto& upload = collection.upload_;
        if (entry >= collection.upload_end_) {
            // Newly committed packets may follow an earlier kick. Enqueued
            // views keep their range alive after the collection drops its root.
            upload.reset();
            if (entry + 1 == collection.entries_.size()) return {};
        } else if (!upload) return {};
        const auto& row = collection.entries_[entry];
        const auto& bank = collection.bank_;
        const uint32_t stride = collection.recipe_->bank.vertex_stride;
        if (mesh.upload_resource || mesh.native_fetch || !mesh.regs || !mesh.vertices.empty() ||
            !mesh.buffer_count || mesh.buffer_count > mesh.buffers.size() || !mesh.index16 || mesh.draw_count ||
            mesh.index_src != range.Data() || mesh.index_count != range.Count() ||
            mesh.base_vertex != -int32_t(range.Minimum()) || range.Maximum() >= bank.count ||
            mesh.vertex_count != uint32_t(range.Maximum()-range.Minimum())+1) return {};
        try {
            const uint64_t bank_bytes = uint64_t(bank.count)*stride;
            if (!bank_bytes || bank_bytes > UINT32_MAX) return {};
            const auto mapping = lease.PhysicalMappingToken(bank.data,uint32_t(bank_bytes));
            if (!mapping) return {};
            if (!lease.ConfirmsPhysicalAllocation(collection.bank_owner_,bank.data,uint32_t(bank_bytes))) return {};
            const auto va = bank.data+uint32_t(range.Minimum())*stride;
            const auto elements = CanonicalElements(lease,mesh,mapping,va,stride);
            if (!elements) return {};
            const auto active_bytes = mesh.vertex_count*stride;
            const auto safe = [&](uint32_t at,uint32_t length) {
                const auto physical = mem::PhysicalFromVirtualInline(at);
                return allow_read(mem::kContiguousBase|physical,length) &&
                       allow_read(mem::kWriteCombineBase|physical,length);
            };
            if (!safe(va,active_bytes)) return {};
            const bool needs_snapshot = !upload;
            if (needs_snapshot) {
                // Try once for these committed packets even if staging fails.
                // A later kick can admit a new suffix without repeating work.
                const bool replacing = collection.upload_end_ != 0;
                collection.upload_end_ = collection.entries_.size();
                upload = Stage(collection,entry,backend,mesh,*elements,mapping,safe,replacing);
            }
            if (!upload || upload->mapping_ != mapping ||
                row.first < upload->first_word_ ||
                range.Minimum() < upload->minimum_ || range.Maximum() > upload->maximum_ ||
                !upload->MatchesShape(mesh,*elements)) return {};
            // Stage just copied every byte of this draw under the writer
            // exclusions. Subsequent draws must match their live active rows.
            if (!needs_snapshot) {
                const auto& storage = upload->root_->Resource()->Storage();
                const auto start = storage.BufferOffset(0) + size_t(range.Minimum()-upload->minimum_)*stride;
                if (!Capture(mapping,[&] {
                    return std::memcmp(mapping.base+va,upload->bytes_->data()+start,active_bytes)==0;
                })) return {};
            }
            const auto payload = upload->root_->SharedPayloads();
            if (payload.size() != 1) return {};
            std::array<GeometryRecord::SharedPayload,8> shared;
            std::copy(dependencies.begin(),dependencies.end(),shared.begin());
            shared[dependencies.size()] = payload.front();
            const auto charged = std::span(shared).first(dependencies.size()+1);
            const auto bytes = dependency_bytes+payload.front().bytes;
            const auto source = upload->root_->Resource();
            const auto first = row.first-upload->first_word_;
            if (auto record = source->CaptureIndexRecord(source,first,row.count,GeometryRecord::DefaultLimit,bytes,charged))
                return record;
            auto view = source->IndexView(first,row.count);
            return view ? GeometryRecord::CaptureResource(std::move(view),GeometryRecord::DefaultLimit,{},bytes,charged) : Record{};
        } catch (const std::bad_alloc&) {
        } catch (const std::system_error&) {
        }
        return {};
    }

private:
    using Elements = std::array<gpu::VertexElement,16>;

    static std::optional<Elements> CanonicalElements(const mem::BackingLease& lease,const gpu::Assembled& mesh,
        mem::BackingMapToken mapping,uint32_t first,uint32_t stride) {
        const auto base = reinterpret_cast<uintptr_t>(mapping.base);
        const uint32_t physical = mem::PhysicalFromVirtualInline(first);
        std::array<uint32_t,16> offsets{};
        for (unsigned slot=0; slot<mesh.buffer_count; ++slot) {
            const auto& buffer = mesh.buffers[slot];
            const auto ptr = reinterpret_cast<uintptr_t>(buffer.src);
            if (ptr < base || ptr-base > UINT32_MAX || buffer.stride != stride ||
                uint64_t(mesh.vertex_count)*stride != buffer.bytes) return {};
            const auto va = uint32_t(ptr-base);
            const auto at = mem::PhysicalFromVirtualInline(va);
            if (at < physical || at-physical >= stride || !lease.PhysicalMappingToken(va,buffer.bytes)) return {};
            offsets[slot] = at-physical;
        }
        Elements elements{};
        for (unsigned slot=0; slot<elements.size(); ++slot) {
            if (!(mesh.regs>>slot&1u)) continue;
            const auto& element = mesh.elements[slot];
            const auto width = RawElementBytes(element.format);
            // Preserve the ordinary draw when its per-draw Float2 scan can
            // affect sampler clamping. The batch root holds no such hint.
            if (element.buffer >= mesh.buffer_count || !width ||
                (element.format == DXGI_FORMAT_R32G32_FLOAT && mesh.vertex_count <= 4096)) return {};
            const uint32_t offset = offsets[element.buffer]+element.offset;
            if (offset > UINT16_MAX || offset+width > stride) return {};
            elements[slot] = {element.format,0,uint16_t(offset)};
        }
        return elements;
    }

    // The ordinary input assembler chooses the host format. Use its fetch
    // width, including padding in three-component integer formats.
    static unsigned RawElementBytes(uint8_t format) noexcept {
        switch (format) {
        case DXGI_FORMAT_R8_UNORM: return 1;
        case DXGI_FORMAT_R16_SNORM: case DXGI_FORMAT_R16_SINT: case DXGI_FORMAT_R8G8_UNORM: return 2;
        case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_UINT: case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R16G16_SNORM: case DXGI_FORMAT_R16G16_SINT: return 4;
        case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R16G16B16A16_SNORM:
        case DXGI_FORMAT_R16G16B16A16_SINT: return 8;
        case DXGI_FORMAT_R32G32B32_FLOAT: return 12;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
        default: return 0;
        }
    }

    template<class Read>
    static bool Capture(mem::BackingMapToken mapping, Read&& read) {
        auto* host = mem::ActiveHostWriteExclusion();
        if (!host || !host->IsBoundCovering(mapping.base,size_t(uint64_t(1)<<32))) return false;
        const auto guest = NativeGuestExecutionDomain().TryCapture();
        if (!guest) return false;
        const auto writes = host->TryCapture();
        return writes && read();
    }

    template<class AllowRead>
    static std::shared_ptr<const IndexedSharedUpload> Stage(IndexedWriterCollection& collection,
        size_t first, gpu::Backend& backend, const gpu::Assembled& mesh, const Elements& elements,
        mem::BackingMapToken mapping, AllowRead&& allow_read, bool replacing) {
        const auto& entries = collection.entries_;
        const auto& bank = collection.bank_;
        const auto words = collection.Words();
        const uint32_t stride = mesh.buffers[0].stride;
        uint32_t minimum = UINT16_MAX, maximum = 0;
        uint64_t original_bytes = 0;
        for (size_t n=first; n<entries.size(); ++n) {
            const auto& row = entries[n];
            const auto indices = words.subspan(row.first,row.count);
            const auto [lo,hi] = std::minmax_element(indices.begin(),indices.end());
            if (*hi >= bank.count || row.primitive != entries[first].primitive) return {};
            minimum = std::min(minimum,uint32_t(*lo));
            maximum = std::max(maximum,uint32_t(*hi));
            original_bytes += uint64_t(*hi-*lo+1)*stride + indices.size_bytes();
        }
        const uint32_t rows = maximum-minimum+1, bank_at = bank.data+minimum*stride;
        const auto indices = words.subspan(entries[first].first);
        const auto bytes_needed = uint64_t(rows)*stride+indices.size_bytes();
        // Later kicks pay for another bank snapshot and upload. Require those
        // uploads to remove at least half of the ordinary geometry payload.
        const auto byte_limit = replacing ? original_bytes/2 : original_bytes-1;
        if (bytes_needed > byte_limit || bytes_needed > GeometryRecord::DefaultLimit-32 ||
            !allow_read(bank_at,rows*stride)) return {};
        gpu::Assembled shape = mesh;
        shape.elements = elements;
        shape.buffers = {};
        shape.buffer_count = 1;
        shape.buffers[0] = {mapping.base+bank_at,rows*stride,stride};
        shape.vertex_count = rows;
        shape.index_src = indices.data();
        shape.index_count = uint32_t(indices.size());
        shape.base_vertex = -int32_t(minimum);
        const GeometryStorageLayout storage(shape);
        if (storage.Bytes() > byte_limit) return {};
        const auto reservation = backend.ReserveOrderedGeometry(storage,OrderedGeometryDispatch::Copy(storage.Bytes()));
        if (!reservation) return {};
        auto bytes = std::make_shared<std::vector<uint8_t>>(storage.Bytes());
        if (!Capture(mapping,[&] { storage.PackZeroed(shape,*bytes); return true; })) return {};
        auto root = reservation->Seal(bytes);
        if (!root) return {};
        auto upload = std::make_shared<IndexedSharedUpload>();
        upload->root_ = std::move(root);
        upload->bytes_ = std::move(bytes);
        upload->mapping_ = mapping;
        upload->first_word_ = entries[first].first;
        upload->minimum_ = minimum;
        upload->maximum_ = maximum;
        return upload;
    }

    bool MatchesShape(const gpu::Assembled& mesh,const Elements& elements) const noexcept {
        const auto& canonical = root_->View();
        if (canonical.regs != mesh.regs || canonical.decode != mesh.decode ||
            canonical.topology != mesh.topology || canonical.strip != mesh.strip ||
            canonical.pretransformed != mesh.pretransformed || canonical.buffers[0].stride != mesh.buffers[0].stride)
            return false;
        for (unsigned slot=0; slot<mesh.elements.size(); ++slot) {
            if (!(mesh.regs>>slot&1u)) continue;
            if (elements[slot].format != canonical.elements[slot].format ||
                elements[slot].offset != canonical.elements[slot].offset) return false;
        }
        return true;
    }
};

} // namespace temp_recomp
