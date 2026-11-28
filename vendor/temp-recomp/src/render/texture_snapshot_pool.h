#pragma once

#include <array>
#include "snapshot_capture_scope.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace temp_recomp {
class PhysicalAllocationLifetime;
class SourceVersionProof;
}

namespace gpu {

// Storage capacity and reuse policy for completed CPU texture snapshots.
// Idle buffers retain weak references to source metadata and no image owners.
struct SnapshotStorageStats {
    bool enabled=false;
    uint64_t requests=0,reused=0,requested_bytes=0,reused_bytes=0,returned=0,dropped=0,evicted=0;
    size_t retained_bytes=0,peak_retained_bytes=0,retained_buffers=0;
};
class SnapshotStoragePool final {
public:
    static constexpr size_t Budget=4u<<20,Slots=16;
    using Allocation = std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime>;
    struct Source {
        const uint8_t* address = nullptr;
        std::weak_ptr<const temp_recomp::PhysicalAllocationLifetime> allocation;
        std::weak_ptr<const temp_recomp::SourceVersionProof> proof;
        temp_recomp::SnapshotCaptureScope::Proof interior;
    };
    struct Buffer {
        std::vector<uint8_t> bytes;
        Source source;
    };
private:
    static size_t Charge(const Buffer& buffer) noexcept {
        return buffer.bytes.capacity()+(buffer.source.interior?buffer.source.interior->BudgetBytes():0);
    }
    struct Slot {Buffer buffer;uint64_t age=0;};
    std::array<Slot,Slots>slots_;
    mutable std::mutex mutex_;
    SnapshotStorageStats stats_{true};
    uint64_t serial_=0;
public:
    Buffer Acquire(size_t bytes, const uint8_t* preferred = nullptr, const Allocation& allocation = {}) {
        std::lock_guard lock(mutex_);
        ++stats_.requests;
        stats_.requested_bytes+=bytes;
        if (!bytes) return {};
        Slot* selected=nullptr;
        for (auto& slot : slots_) {
            if (slot.buffer.bytes.capacity() != bytes) continue;
            if (!selected) selected=&slot;
            if (!allocation) break;
            const auto& prior=slot.buffer.source;
            if (prior.address==preferred && !prior.allocation.owner_before(allocation) &&
                !allocation.owner_before(prior.allocation)) {
                selected=&slot;
                break;
            }
        }
        if (!selected) return {};
        stats_.retained_bytes-=Charge(selected->buffer);
        --stats_.retained_buffers;
        ++stats_.reused;
        stats_.reused_bytes+=bytes;
        return std::exchange(selected->buffer, Buffer{});
    }
    void Retire(std::vector<uint8_t>&&bytes, Source source)noexcept{
        const auto capacity=bytes.capacity();
        if(!capacity)return;
        const auto metadata=source.interior?source.interior->BudgetBytes():0;
        Buffer evicted;
        try{
            std::lock_guard lock(mutex_);++stats_.returned;
            if(capacity>Budget||metadata>Budget-capacity||capacity!=bytes.size()){++stats_.dropped;return;}
            const auto charge=capacity+metadata;
            Slot*chosen=nullptr;
            if(charge<=Budget-stats_.retained_bytes)
                for(auto&slot:slots_)if(!slot.buffer.bytes.capacity()){chosen=&slot;break;}
            if(!chosen)for(auto&slot:slots_){
                const auto old=Charge(slot.buffer);
                if(old&&charge<=Budget-(stats_.retained_bytes-old)&&(!chosen||slot.age<chosen->age))chosen=&slot;
            }
            if(!chosen){++stats_.dropped;return;}
            if(chosen->buffer.bytes.capacity()){
                stats_.retained_bytes-=Charge(chosen->buffer);--stats_.retained_buffers;
                evicted=std::move(chosen->buffer);++stats_.evicted;
            }
            chosen->buffer={std::move(bytes),std::move(source)};chosen->age=++serial_;
            stats_.retained_bytes+=charge;++stats_.retained_buffers;
            stats_.peak_retained_bytes=std::max(stats_.peak_retained_bytes,stats_.retained_bytes);
        }catch(...){/* Destruction still frees the caller's ordinary vector. */}
        // Evicted storage frees outside the pool mutex; no byte allocation here.
    }
    void Retire(std::vector<uint8_t>&& bytes) noexcept { Retire(std::move(bytes), Source{}); }
    SnapshotStorageStats Stats()const {std::lock_guard lock(mutex_);return stats_;}
    void Purge(){
        std::array<Buffer,Slots>retired;
        {std::lock_guard lock(mutex_);for(size_t i=0;i<Slots;++i)retired[i]=std::exchange(slots_[i].buffer, Buffer{});
         stats_.retained_bytes=0;stats_.retained_buffers=0;}
    }
};
} // namespace gpu
