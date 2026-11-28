// Semantic program storage for native load/select APIs. No source opcodes,
// guest addresses, GPU memory, image buffers or device-specific slot count.
// Caller serializes Load/Snapshot/Reset and owns render-state publication.
#pragma once
#include "xbox_vertex_constants.h"
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>
#include <limits>
#include <type_traits>

namespace temp_recomp {
template<size_t Capacity>class NativeVertexProgramStore {
    static_assert(Capacity>0);
    // One strong reference per distinct loaded program, rather than per
    // instruction. Slot indices and pool reference counts remain bounded by
    // Capacity. Queued snapshots retain their own immutable program owners.
    using Index=std::conditional_t<(Capacity<UINT16_MAX),uint16_t,size_t>;
    static constexpr Index empty=std::numeric_limits<Index>::max();
    struct Slot{Index owner=empty,index=0;};
    std::array<Slot,Capacity>slots_{};
    std::array<std::shared_ptr<const gpu::VertexProgram>,Capacity>owners_{};
    std::array<Index,Capacity>references_{};
    size_t pool_size_=0;
    std::array<std::weak_ptr<const gpu::VertexProgram>,Capacity>snapshots_{};
    // Exclusive source-slot END for each cached executable prefix. Weak owners
    // do not retain payloads;writes outside that prefix cannot change its code.
    std::array<Index,Capacity>snapshot_ends_{};
    const std::shared_ptr<const gpu::VertexProgram>& Owner(const Slot&slot)const{
        static const std::shared_ptr<const gpu::VertexProgram> absent;
        return slot.owner==empty?absent:owners_[slot.owner];
    }
public:
    static constexpr size_t Slots=Capacity;
    NativeVertexProgramStore()=default;
    NativeVertexProgramStore(const NativeVertexProgramStore&)=default;
    NativeVertexProgramStore&operator=(const NativeVertexProgramStore&)=default;
    NativeVertexProgramStore(NativeVertexProgramStore&&other)noexcept
        :slots_(other.slots_),owners_(std::move(other.owners_)),references_(other.references_),
         pool_size_(other.pool_size_),snapshots_(std::move(other.snapshots_)),snapshot_ends_(other.snapshot_ends_){other.Reset();}
    NativeVertexProgramStore&operator=(NativeVertexProgramStore&&other)noexcept{
        if(this!=&other){
            slots_=other.slots_;owners_=std::move(other.owners_);references_=other.references_;
            pool_size_=other.pool_size_;snapshots_=std::move(other.snapshots_);snapshot_ends_=other.snapshot_ends_;other.Reset();
        }
        return*this;
    }

    // Empty/bad uploads preserve storage. Size is the only user callback here;
    // it executes before any slot or ownership change.
    bool Load(size_t first,std::shared_ptr<const gpu::VertexProgram>program){
        const size_t count=program?program->Size():0;
        if(first>Capacity||count>Capacity-first)throw std::out_of_range("Native program upload exceeds slot storage");
        if(!count)return false;
        Index owner=slots_[first].owner;
        if(owner!=empty&&owners_[owner]==program){
            bool same=true;
            for(size_t i=0;i<count;++i)if(slots_[first+i].owner!=owner||slots_[first+i].index!=i){same=false;break;}
            if(same)return false;
        }else{
            owner=empty;
            for(size_t n=0;n<pool_size_;++n)if(owners_[n]==program){owner=Index(n);break;}
        }
        // The argument owns the incoming program throughout replacement. Keep
        // its existing pool entry even if all its old slots are overwritten.
        for(size_t i=0;i<count;++i){auto&slot=slots_[first+i];
            if(slot.owner!=empty&&!--references_[slot.owner]&&slot.owner!=owner)owners_[slot.owner].reset();
            slot={};
        }
        if(owner==empty){
            // Clearing at least one slot leaves fewer than Capacity distinct
            // owners, so a free entry necessarily exists. No allocations.
            for(size_t n=0;n<pool_size_;++n)if(!owners_[n]){owner=Index(n);break;}
            if(owner==empty)owner=Index(pool_size_++);
            owners_[owner]=std::move(program);
        }
        references_[owner]+=Index(count);
        for(size_t i=0;i<count;++i)slots_[first+i]={owner,Index(i)};
        // Starts at/after the upload end and prefixes ending at/before its
        // start are independent. Overlaps still discard the exact old owner.
        for(size_t entry=0;entry<first+count;++entry)if(snapshot_ends_[entry]>first){
            snapshots_[entry].reset();snapshot_ends_[entry]=0;
        }
        return true;
    }
    void Reset()noexcept{
        for(auto&slot:slots_)slot={};
        for(auto&owner:owners_)owner.reset();
        references_.fill(0);pool_size_=0;
        for(auto&cached:snapshots_)cached.reset();snapshot_ends_.fill(0);
    }
    size_t LoadedSlots()const noexcept{
        size_t n=0;for(const auto&slot:slots_)n+=slot.owner!=empty;return n;
    }
    // Factory must own the exact semantic vector it receives. The normal
    // renderer uses CreateNativeVertexProgram;tests may supply a CPU owner.
    // Undefined slots or missing END reject before publishing a new snapshot.
    // Existing snapshots remain immutable through subsequent loads/reset.
    template<class Factory>
    std::shared_ptr<const gpu::VertexProgram> Snapshot(size_t first,Factory&&factory){
        if(first>=Capacity)throw std::out_of_range("Native program entry exceeds slot storage");
        if(auto cached=snapshots_[first].lock())return cached;
        const auto initial=Owner(slots_[first]);
        if(!initial)throw std::logic_error("Native program entry is unloaded");
        // Metadata describes the first END in this exact immutable reader.
        // Check every live slot through that END before reusing its owner.
        // Mixed uploads/interior entries still use the ordinary checked scan.
        if(slots_[first].index==0){
            size_t prefix=0;
            if(!initial->EndPrefix(prefix))if(const auto*layout=initial->ConstantLayout())prefix=layout->FirstEndPrefixSize();
            if(prefix&&prefix<=Capacity-first){
                const Index owner=slots_[first].owner;size_t n=0;
                for(;n<prefix;++n)if(slots_[first+n].owner!=owner||slots_[first+n].index!=n)break;
                if(n==prefix){snapshots_[first]=initial;snapshot_ends_[first]=Index(first+prefix);return initial;}
            }
        }
        bool original=slots_[first].index==0;
        size_t count=0;
        for(size_t slot=first;slot<Capacity;++slot){
            const auto&loaded=slots_[slot];
            if(!Owner(loaded))throw std::logic_error("Native program crosses an unloaded slot");
            auto instruction=Owner(loaded)->Read(loaded.index);
            original=original&&Owner(loaded)==initial&&loaded.index==slot-first;
            ++count;
            if(instruction.end){
                // Keep the existing program/key for a complete original prefix.
                // Renderers already stop at its first END even if Size is larger.
                std::shared_ptr<const gpu::VertexProgram>result=initial;
                if(!original){
                    std::vector<gpu::VertexInstruction>code;code.reserve(count);
                    for(size_t n=0;n<count;++n){const auto&item=slots_[first+n];code.push_back(Owner(item)->Read(item.index));}
                    result=factory(std::move(code));
                }
                if(!result)throw std::logic_error("Native program snapshot factory returned no owner");
                snapshots_[first]=result;snapshot_ends_[first]=Index(first+count);return result;
            }
        }
        throw std::logic_error("Native program has no END within slot storage");
    }
};
}
