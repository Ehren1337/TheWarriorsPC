#pragma once

#include "vertex_assembly.h"
#include "native_geometry/record.h"
#include "../runtime/indexed_command_provenance.h"
#include "../runtime/indexed_packer_packet.h"
#include "../runtime/indexed_source_call_scope.h"
#include "../runtime/indexed_source_reads.h"
#include "indexed_packer_handoff.h"

#include <new>

namespace temp_recomp {

// Raw host input layout shared by the saved draw path and the committed writer.
struct IndexedRawDrawInputs {
    uint16_t regs = 0;
    uint64_t decode = 0;
    std::array<gpu::VertexElement,16> elements{};

    static std::optional<IndexedRawDrawInputs> Describe(const IndexedGeometryLayout& layout,
                                                        uint32_t stride, uint32_t vertex_span) {
        IndexedRawDrawInputs result;
        for (unsigned slot=0; slot<layout.attributes.size(); ++slot) {
            const auto& attribute = layout.attributes[slot];
            if (!attribute.format) continue;
            const auto type = gpu::VertexFormat(attribute.format);
            // Short Float2 ranges may use the ordinary UV scan for sampler clamping.
            if (type == gpu::VertexFormat::Float2 && vertex_span <= 4096) return {};
            uint8_t format, conversion;
            uint32_t bytes;
            if (!gpu::NativeRawVertexElement(type,format,conversion,bytes) ||
                uint32_t(attribute.offset)+bytes>stride || (attribute.offset&3)) return {};
            result.elements[slot] = {format,0,attribute.offset};
            result.regs |= uint16_t(1u<<slot);
            result.decode |= uint64_t(conversion)<<(4*slot);
        }
        return result;
    }

    bool Matches(const gpu::Assembled& shape) const noexcept {
        if (shape.regs!=regs || shape.decode!=decode) return false;
        for (unsigned slot=0; slot<elements.size(); ++slot) {
            if (!(regs>>slot&1u)) continue;
            const auto& expected=elements[slot];
            const auto& actual=shape.elements[slot];
            if (actual.buffer || actual.format!=expected.format || actual.offset!=expected.offset) return false;
        }
        return true;
    }
};

// Producer-owned, synchronous publication of one sealed bank and its original
// commands. The packet and command spans belong to the enclosing producer.
// Queued views retain the sealed GPU owner independently of this scope.
class IndexedPreparedDraws {
    using Record = std::shared_ptr<const GeometryRecord>;
public:
    struct Selection {
        Record geometry;
        IndexedGeometryLayout layout;
        std::array<uint8_t,256> row;
    };

    IndexedPreparedDraws(const void* backend, const IndexedOutputObserver& output,
                         const IndexedPackerPacket& packet, const SealedIndexedPackerGeometry& sealed,
                         uint32_t bank, uint32_t ring, uint32_t ring_bytes,
                         std::span<const IndexedPublishedCommand> commands,
                         std::span<const uint16_t> indices) :
        previous_(active_), backend_(backend), output_(output), packet_(packet),
        root_(sealed.Record()), bank_(bank), publication_(ring,ring_bytes,commands,indices,nullptr,nullptr) {
        const auto payloads = root_ ? root_->SharedPayloads() : std::span<const GeometryRecord::SharedPayload>{};
        if (publication_.Serial() && sealed.Matches(backend_,packet_) && payloads.size()==1 &&
            packet_.IndexBytes().size()==indices.size_bytes() &&
            !std::memcmp(packet_.IndexBytes().data(),indices.data(),indices.size_bytes()))
            active_=this;
    }
    IndexedPreparedDraws(const IndexedPreparedDraws&) = delete;
    IndexedPreparedDraws& operator=(const IndexedPreparedDraws&) = delete;
    ~IndexedPreparedDraws() { if(active_==this)active_=previous_; }

    static const IndexedPreparedDraws* Current(const void* backend) noexcept {
        return active_ && active_->backend_==backend && IndexedCommandPublicationScope::Current()==&active_->publication_ &&
            IndexedSourceCallScope::OwnsOnlyPendingOutput(active_->output_) ? active_ : nullptr;
    }

    std::optional<Selection> Select(const mem::BackingLease& lease, IndexedCommandExtent extent,
                                    std::span<const uint16_t> indices,
                                    const std::array<IndexedSourceAttributeSpan,16>& spans,
                                    uint32_t minimum,uint32_t maximum,uint16_t constants,
                                    bool pretransformed) const {
        if(Current(backend_)!=this)return {};
        const auto command=publication_.Match(lease,extent,indices);
        if(!command || extent.primitive!=6 || indices.size()<3) return {};
        const auto& shape=root_->View();
        const auto stride=shape.buffers[0].stride;
        const auto total=uint64_t(shape.vertex_count)*stride;
        const auto encoding=packet_.GpuInput();
        if (!encoding.encoding || stride!=encoding.encoding->packed_stride ||
            shape.vertex_count!=encoding.leading+uint64_t(encoding.columns)*encoding.rows ||
            !stride || stride>256 || !total || total>UINT32_MAX ||
            shape.buffer_count!=1 || shape.buffers[0].bytes!=total ||
            shape.pretransformed!=pretransformed || shape.base_vertex || !shape.index16 ||
            shape.index_count!=packet_.IndexCount() || shape.draw_count || shape.native_fetch ||
            shape.topology!=gpu::Topology::Triangles || !shape.strip) return {};

        const auto identity=output_.PublishableBankIdentity(lease,bank_,uint32_t(total));
        if (!identity) return {};
        const auto mapping=lease.PhysicalMappingToken(bank_,uint32_t(total));
        const IndexedGeometryGeneration bank{mapping.generation,identity,publication_.Serial(),
            mem::PhysicalFromVirtualInline(bank_),shape.vertex_count,stride};
        const auto layout=DescribeIndexedSourceRows(bank,spans,minimum,maximum,constants,pretransformed);
        if (!layout) return {};
        const auto inputs=IndexedRawDrawInputs::Describe(*layout,stride,maximum-minimum+1);
        if (!inputs || !inputs->Matches(shape)) return {};
        try {
            auto geometry=root_->SelectIndexView(command->first,command->count);
            if(!geometry)return {};
            Selection result{std::move(geometry),*layout,{}};
            if (!packet_.ReadPackedRow(indices.back(),std::span(result.row).first(stride))) return {};
            return result;
        }catch(const std::bad_alloc&){
        }catch(const std::length_error&){
        }
        return {};
    }

private:
    inline static thread_local const IndexedPreparedDraws* active_=nullptr;
    const IndexedPreparedDraws* previous_;
    const void* backend_;
    const IndexedOutputObserver& output_;
    const IndexedPackerPacket& packet_;
    Record root_;
    uint32_t bank_;
    IndexedCommandPublicationScope publication_;
};

} // namespace temp_recomp
