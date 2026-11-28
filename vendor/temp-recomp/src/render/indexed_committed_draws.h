#pragma once

#include "native_graphics_backend.h"
#include "../runtime/indexed_writer_collection.h"
#include "indexed_prepared_draws.h"

namespace temp_recomp {

// Offers immutable producer bytes only after the original writer committed
// the same strip and the original parser accepted that exact command extent.
class IndexedCommittedDraws {
    using Selection = IndexedPreparedDraws::Selection;

public:
    static bool HasPendingBank(const IndexedWriterCollection& collection) noexcept {
        return collection.deferred_ && collection.deferred_ == IndexedSourceCallScope::SoleDeferredPublication();
    }

    IndexedCommittedDraws(gpu::Backend& backend, IndexedWriterCollection& collection) noexcept
        : backend_(backend), collection_(collection) {}

    std::optional<Selection> Select(mem::BackingLease& lease, IndexedCommandExtent extent,
                                    std::span<const uint16_t> indices,
                                    const std::array<IndexedSourceAttributeSpan,16>& spans,
                                    uint32_t minimum, uint32_t maximum, uint16_t constants,
                                    bool pretransformed) const {
        if (!HasPendingBank(collection_) || extent.primitive!=6 || indices.size()<3) return {};
        const auto at=collection_.Find(extent,indices.size());
        if (!at || !collection_.Matches(lease,extent,indices,*at)) return {};
        const auto pending=collection_.deferred_->Current(lease);
        if (!pending || &pending->Recipe()!=collection_.recipe_ ||
            !pending->Bank().SameStorage(collection_.bank_) || pending->Bank().count!=collection_.bank_.count) return {};

        const auto& bank=pending->Bank();
        const uint32_t stride=pending->Recipe().bank.vertex_stride;
        const uint64_t size=uint64_t(bank.count)*stride;
        if (!stride || stride>256 || !size || size>UINT32_MAX) return {};
        const uint32_t bytes=uint32_t(size);
        const auto identity=pending->BankIdentity(lease,bytes);
        const auto mapping=lease.PhysicalMappingToken(bank.data,bytes);
        if (!identity || !mapping || !lease.ConfirmsPhysicalAllocation(collection_.bank_owner_,bank.data,bytes)) return {};

        const auto& packet=pending->Snapshot();
        const auto words=packet.IndexBytes();
        const uint32_t first=collection_.entries_[*at].first;
        if ((uint64_t(first)+indices.size())*2>words.size() ||
            std::memcmp(words.data()+size_t(first)*2,indices.data(),indices.size_bytes())) return {};
        const IndexedGeometryGeneration generation{mapping.generation,identity,collection_.Serial(),
            mem::PhysicalFromVirtualInline(bank.data),bank.count,stride};
        const auto layout=DescribeIndexedSourceRows(generation,spans,minimum,maximum,constants,pretransformed);
        if (!layout) return {};
        const auto inputs=IndexedRawDrawInputs::Describe(*layout,stride,maximum-minimum+1);
        if (!inputs || !pending->RetainedRowsMatch(lease,minimum,maximum)) return {};

        try {
            auto& root=collection_.deferred_geometry_;
            if (!root) {
                gpu::Assembled shape;
                shape.vertex_count=bank.count;
                shape.regs=inputs->regs;
                shape.decode=inputs->decode;
                shape.elements=inputs->elements;
                shape.buffers[0]={mapping.base+bank.data,bytes,stride};
                shape.buffer_count=1;
                shape.index_src=words.data();
                shape.index16=true;
                shape.index_count=packet.IndexCount();
                shape.strip=true;
                shape.pretransformed=pretransformed;
                const GeometryStorageLayout storage(shape);
                const auto sealed=SealOutsideBacking(lease,pending->Recipe(),storage,packet);
                if (!sealed || !sealed->Matches(&backend_,packet) ||
                    sealed->Record()->SharedPayloads().size()!=1 ||
                    !HasPendingBank(collection_) || collection_.deferred_->Current(lease)!=pending ||
                    pending->BankIdentity(lease,bytes)!=identity || collection_.Find(extent,indices.size())!=at ||
                    !collection_.Matches(lease,extent,indices,*at) || !pending->RetainedRowsMatch(lease,minimum,maximum)) return {};
                root=sealed->Record();
                collection_.geometry_source_=pending;
                collection_.geometry_backend_=&backend_;
            }
            if (collection_.geometry_source_!=pending || collection_.geometry_backend_!=&backend_ ||
                root->View().pretransformed!=pretransformed || !inputs->Matches(root->View())) return {};
            auto geometry=root->SelectIndexView(first,uint32_t(indices.size()));
            if (!geometry) return {};
            Selection result{std::move(geometry),*layout,{}};
            if (packet.ReadPackedRow(indices.back(),std::span(result.row).first(stride))) return result;
        } catch (const std::bad_alloc&) {
        } catch (const std::length_error&) {
        } catch (const std::system_error&) {
            if (!lease.Held()) throw;
        }
        return {};
    }

private:
    std::optional<SealedIndexedPackerGeometry> SealOutsideBacking(mem::BackingLease& lease,
        const IndexedPackerBindingRecipe& recipe,const GeometryStorageLayout& layout,
        const IndexedPackerPacket& packet) const {
        lease.Unlock();
        std::optional<SealedIndexedPackerGeometry> sealed;
        try {
            sealed=SealedIndexedPackerGeometry::Seal(backend_,recipe,layout,packet);
        } catch (...) {
            lease.Lock();
            throw;
        }
        lease.Lock();
        return sealed;
    }

    gpu::Backend& backend_;
    IndexedWriterCollection& collection_;
};

} // namespace temp_recomp
