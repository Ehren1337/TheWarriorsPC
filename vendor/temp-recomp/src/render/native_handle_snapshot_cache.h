// Bounded reuse of immutable native snapshots keyed by external handles.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <utility>
namespace temp_recomp {
// The caller serializes access. A returned reference is borrowed until the
// next mutating cache operation; consumers copy shared ownership before then.
// Eviction only drops cache ownership. Selected/queued resources remain alive.
// Match/build callbacks must not reenter or mutate this cache.
template<class Payload,size_t Capacity>class NativeHandleSnapshotCache {
    static_assert(Capacity>0);
    std::unordered_map<uint32_t,std::shared_ptr<Payload>>entries_;
public:
    template<class Matches,class Build>
    const std::shared_ptr<Payload>&Get(uint32_t handle,Matches&&matches,Build&&build){
        auto found=entries_.find(handle);
        if(found!=entries_.end()&&matches(*found->second))return found->second;
        // Build completely before replacing an old definition or evicting.
        auto next=build();
        if(!next)throw std::invalid_argument("Native snapshot factory returned no payload");
        if(found!=entries_.end()){found->second=std::move(next);return found->second;}
        if(entries_.size()==Capacity)entries_.erase(entries_.begin());
        return entries_.emplace(handle,std::move(next)).first->second;
    }
    void Erase(uint32_t handle){entries_.erase(handle);}
    size_t Size()const noexcept{return entries_.size();}
};
} // namespace temp_recomp
