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
// Carried forward from the project's bundled runtime/gpu/snapshot_storage.h.
// Optional bounded reuse of CPU snapshot storage. No record/GPU ownership cache.
#pragma once
#include "texture_snapshot_pool.h"
#include "../runtime/core/host_memory_writes.h"
#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
namespace temp_recomp { class PhysicalAllocationLifetime; }
namespace gpu {
inline bool SnapshotStorageReuse(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_SNAPSHOT_STORAGE_REUSE");
        if(!v||!std::strcmp(v,"1"))return true;if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_SNAPSHOT_STORAGE_REUSE must be0or1");}();return enabled;
}

inline std::shared_ptr<SnapshotStoragePool> SnapshotPool(){
    // Live storage leases keep this state alive after static-owner shutdown.
    // Its final destructor frees all idle buffers; no process-lifetime leak.
    static auto pool=std::make_shared<SnapshotStoragePool>();return pool;
}
inline SnapshotStorageStats GetSnapshotStorageStats(){
    return SnapshotStorageReuse()?SnapshotPool()->Stats():SnapshotStorageStats{};
}
inline void PurgeSnapshotStorage(){if(SnapshotStorageReuse())SnapshotPool()->Purge();}

struct SnapshotPayloadObservation {
    std::atomic<size_t> buffers{0}, capacity{0};
    static bool Enabled() noexcept {
        static const bool enabled = std::getenv("TEMP_RECOMP_HOST_HEAP_FRAMES") != nullptr;
        return enabled;
    }
};
inline SnapshotPayloadObservation live_snapshot_payload;

class SnapshotStorage final {
    std::shared_ptr<SnapshotStoragePool>pool_;
    SnapshotStoragePool::Buffer buffer_;
    bool contents_reused_ = false;
public:
    SnapshotStorage()noexcept=default; // GPU-only records have no CPU storage lease.
    explicit SnapshotStorage(std::span<const uint8_t>source, const SnapshotStoragePool::Allocation& allocation={},
                             bool exact=false):
        pool_(SnapshotStorageReuse()?SnapshotPool():nullptr),
        buffer_(pool_?pool_->Acquire(source.size(),exact?source.data():nullptr,
                                    exact?allocation:SnapshotStoragePool::Allocation{}):SnapshotStoragePool::Buffer{}){
        exact=exact&&pool_&&allocation;
        auto prior=std::exchange(buffer_.source,SnapshotStoragePool::Source{});
        const bool same=allocation&&prior.address==source.data()&&
                        !prior.allocation.owner_before(allocation)&&!allocation.owner_before(prior.allocation);
        if(same){
            const auto proof=prior.proof.lock();
            contents_reused_=proof&&proof->Unchanged(source.data(),source.size());
        }
        if(exact){
            auto interior=same?std::move(prior.interior):temp_recomp::SnapshotCaptureScope::Proof{};
            if(!contents_reused_){
                contents_reused_=temp_recomp::SnapshotCaptureScope::ReuseOrCopy(source.data(),source.size(),
                    same&&buffer_.bytes.size()==source.size()?buffer_.bytes.data():nullptr,interior,[&]{
                        buffer_.bytes.assign(source.begin(),source.end());
                        return buffer_.bytes.data();
                    });
            }
            buffer_.source={source.data(),allocation,{},std::move(interior)};
        }else if(!contents_reused_)buffer_.bytes.assign(source.begin(),source.end());
        if (buffer_.bytes.capacity() && SnapshotPayloadObservation::Enabled()) {
            live_snapshot_payload.buffers.fetch_add(1, std::memory_order_relaxed);
            live_snapshot_payload.capacity.fetch_add(buffer_.bytes.capacity(), std::memory_order_relaxed);
        }
    }
    ~SnapshotStorage(){
        if (buffer_.bytes.capacity() && SnapshotPayloadObservation::Enabled()) {
            live_snapshot_payload.capacity.fetch_sub(buffer_.bytes.capacity(), std::memory_order_relaxed);
            live_snapshot_payload.buffers.fetch_sub(1, std::memory_order_relaxed);
        }
        if (pool_) pool_->Retire(std::move(buffer_.bytes), std::move(buffer_.source));
    }
    // The caller supplies a proof for the read that produced this buffer.
    void RememberProvenSource(SnapshotStoragePool::Source source) noexcept {
        if (pool_) {
            source.interior=std::move(buffer_.source.interior);
            buffer_.source=std::move(source);
        }
    }
    bool ContentsReused() const noexcept { return contents_reused_; }
    SnapshotStorage(const SnapshotStorage&)=delete;
    SnapshotStorage&operator=(const SnapshotStorage&)=delete;
    SnapshotStorage(SnapshotStorage&&)=delete;
    SnapshotStorage&operator=(SnapshotStorage&&)=delete;
    const uint8_t*data()const noexcept{return buffer_.bytes.data();}
    size_t size()const noexcept{return buffer_.bytes.size();}
    bool empty()const noexcept{return buffer_.bytes.empty();}
    operator std::span<const uint8_t>()const noexcept{return buffer_.bytes;}
};
}
