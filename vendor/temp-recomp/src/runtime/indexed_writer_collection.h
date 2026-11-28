#pragma once

#include "indexed_command_provenance.h"
#include "indexed_shared_upload_enabled.h"
#include "indexed_writer_publication.h"

#include <memory>
#include <vector>

namespace temp_recomp {

class IndexedSharedUpload;
class IndexedCommittedDraws;
class GeometryRecord;

// Original writers may kick immediately, defer several packets, or refill
// the ring. Only packets already committed in this render scope may share
// storage. No borrowed guest buffer escapes the writer's protected read.
class IndexedWriterCollection {
public:
    struct Entry {
        uint32_t physical, bytes;
        uint16_t first, count;
        uint8_t primitive;
    };

    explicit IndexedWriterCollection(bool enabled = IndexedSharedUploadEnabled()) noexcept :
        previous_(active_), shared_upload_enabled_(enabled), deferred_(IndexedSourceCallScope::SoleDeferredPublication()) {
        if ((!enabled && !deferred_) || IndexedCommandPublicationScope::Current() ||
            (IndexedWriterObservationScope::Current() && !Current())) return;
        serial_ = NextIndexedCommandSerial();
        if (!serial_) return;
        observer_.emplace(this,&Record);
        active_ = this;
    }
    ~IndexedWriterCollection() { if (active_ == this) active_ = previous_; }
    IndexedWriterCollection(const IndexedWriterCollection&) = delete;
    IndexedWriterCollection& operator=(const IndexedWriterCollection&) = delete;

    static IndexedWriterCollection* Current() noexcept {
        return active_ && IndexedWriterObservationScope::Current() ==
            std::addressof(*active_->observer_) ? active_ : nullptr;
    }
    uint64_t Serial() const noexcept { return serial_; }

    std::optional<size_t> Consume(const mem::BackingLease& lease, IndexedCommandExtent extent,
                                  std::span<const uint16_t> actual) noexcept {
        const auto at = Find(extent, actual.size());
        if (!at) return {};
        next_ = *at + 1;
        return Matches(lease,extent,actual,*at) ? at : std::nullopt;
    }

    std::span<const Entry> Entries() const noexcept { return entries_; }
    std::span<const uint16_t> Words() const noexcept { return words_; }

private:
    friend class IndexedSharedUpload;
    friend class IndexedCommittedDraws;

    std::optional<size_t> Find(IndexedCommandExtent extent, size_t count) const noexcept {
        if (Current() != this || extent.scope != serial_ || !extent.begin || extent.end <= extent.begin)
            return {};
        const uint32_t bytes = extent.end - extent.begin;
        const uint32_t physical = mem::PhysicalFromVirtualInline(extent.begin);
        auto entry = entries_.begin()+next_;
        if (entry != entries_.end() && entry->physical < physical)
            entry = std::lower_bound(entry+1,entries_.end(),physical,
                [](const Entry& row,uint32_t at) { return row.physical < at; });
        if (entry == entries_.end() || entry->physical != physical ||
            entry->bytes != bytes || entry->primitive != extent.primitive || count != entry->count) return {};
        return size_t(entry - entries_.begin());
    }

    bool Matches(const mem::BackingLease& lease, IndexedCommandExtent extent,
                 std::span<const uint16_t> actual, size_t at) const noexcept {
        const auto& command = entries_[at];
        return lease.ConfirmsPhysicalAllocation(ring_owner_, extent.begin, command.bytes) &&
            !std::memcmp(actual.data(), words_.data()+command.first, actual.size_bytes());
    }

    // The bank and physical ring witnesses are invariant for this retained
    // prefix. Four times as many packet descriptors fit in less metadata
    // than the previous full-packet entries. The word budget is unchanged.
    static constexpr size_t MaximumPackets = 1024, MaximumWords = 65536;
    static_assert(sizeof(Entry)==16 && MaximumPackets*sizeof(Entry)<256*sizeof(IndexedCommittedPacket));
    static void Record(void* context,const IndexedCommittedPacket& packet,
                       std::span<const uint8_t> bytes) noexcept {
        static_cast<IndexedWriterCollection*>(context)->Append(packet,bytes);
    }

    void Append(const IndexedCommittedPacket& packet,std::span<const uint8_t> bytes) noexcept {
        if (closed_) return;
        const uint32_t physical = mem::PhysicalFromVirtualInline(packet.begin);
        if (!packet.recipe || !packet.bank_owner || !packet.ring_owner ||
            packet.end <= packet.begin || !packet.primitive || packet.primitive > 10 ||
            !packet.count || packet.count > UINT16_MAX || bytes.size() != size_t(packet.count)*2 ||
            entries_.size() == MaximumPackets || packet.count > MaximumWords-words_.size() ||
            (!entries_.empty() && (packet.recipe != recipe_ || !packet.bank.SameStorage(bank_) ||
                packet.bank.count != bank_.count || packet.bank_owner != bank_owner_ ||
                packet.ring_owner != ring_owner_ || physical < entries_.back().physical + entries_.back().bytes))) {
            closed_ = true;
            return;
        }
        try {
            const size_t first = words_.size();
            if (entries_.size()==entries_.capacity())
                entries_.reserve(std::clamp(entries_.size()*2,size_t(16),MaximumPackets));
            if (first+packet.count>words_.capacity())
                words_.reserve(std::min(MaximumWords,std::max(first+packet.count,words_.capacity()*2)));
            if (entries_.empty()) {
                recipe_ = packet.recipe;
                bank_ = packet.bank;
                bank_owner_ = packet.bank_owner;
                ring_owner_ = packet.ring_owner;
            }
            words_.resize(first+packet.count);
            std::memcpy(words_.data()+first,bytes.data(),bytes.size());
            entries_.push_back({physical,packet.end-packet.begin,uint16_t(first),uint16_t(packet.count),uint8_t(packet.primitive)});
        } catch (const std::bad_alloc&) {
            closed_ = true;
        }
    }

    inline static thread_local IndexedWriterCollection* active_ = nullptr;
    IndexedWriterCollection* previous_;
    uint64_t serial_ = 0;
    size_t next_ = 0, upload_end_ = 0;
    bool closed_ = false;
    const bool shared_upload_enabled_;
    IndexedDeferredPublication* const deferred_;
    std::optional<IndexedWriterObservationScope> observer_;
    const IndexedPackerBindingRecipe* recipe_ = nullptr;
    IndexedBankBinding bank_{};
    mem::PhysicalAllocationWitness bank_owner_, ring_owner_;
    std::vector<Entry> entries_;
    std::vector<uint16_t> words_;
    std::shared_ptr<const IndexedSharedUpload> upload_;
    std::shared_ptr<const GeometryRecord> deferred_geometry_;
    std::shared_ptr<const IndexedDeferredPacker> geometry_source_;
    const void* geometry_backend_ = nullptr;
};

inline uint64_t CurrentIndexedDrawSerial() noexcept {
    if (const auto* diagnostic = IndexedCommandPublicationScope::Current()) return diagnostic->Serial();
    const auto* collection = IndexedWriterCollection::Current();
    return collection ? collection->Serial() : 0;
}

} // namespace temp_recomp
