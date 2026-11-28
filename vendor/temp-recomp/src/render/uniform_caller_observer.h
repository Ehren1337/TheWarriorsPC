// Diagnostic caller/argument frequencies, not renderer state or a compatibility
// policy. Fixed storage; snapshots are approximate while writers remain active.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
namespace temp_recomp {
template<size_t Capacity=128>
class UniformCallerTable {
    static_assert(Capacity && !(Capacity&(Capacity-1)));
    struct Slot {std::atomic<uint64_t> key{0},calls{0};};
    std::array<Slot,Capacity> slots_{};
    std::atomic<uint64_t> overflow_{0},unclassified_{0};
public:
    struct Row {uint32_t caller,first,words;uint64_t calls;};
    struct View {std::array<Row,Capacity> rows{};size_t size=0;uint64_t overflow=0,unclassified=0;};
    void Unclassified(){unclassified_.fetch_add(1,std::memory_order_relaxed);}
    void Record(uint32_t caller,uint32_t first,uint32_t words){
        if(!caller||first>65535||words>65535){Unclassified();return;}
        const uint64_t key=(uint64_t(caller)<<32)|(uint64_t(first)<<16)|words;
        uint64_t hash=key;hash^=hash>>33;hash*=0xff51afd7ed558ccdull;hash^=hash>>33;
        for(size_t n=0;n<Capacity;++n){
            auto&slot=slots_[(size_t(hash)+n)&(Capacity-1)];
            uint64_t found=slot.key.load(std::memory_order_acquire);
            if(!found){uint64_t empty=0;
                if(slot.key.compare_exchange_strong(empty,key,std::memory_order_acq_rel))found=key;
                else found=empty;}
            if(found==key){slot.calls.fetch_add(1,std::memory_order_relaxed);return;}
        }
        overflow_.fetch_add(1,std::memory_order_relaxed);
    }
    View Snapshot()const{
        View out;out.overflow=overflow_.load(std::memory_order_relaxed);out.unclassified=unclassified_.load(std::memory_order_relaxed);
        for(const auto&slot:slots_){const auto key=slot.key.load(std::memory_order_acquire);if(!key)continue;
            out.rows[out.size++]={uint32_t(key>>32),uint32_t((key>>16)&65535),uint32_t(key&65535),slot.calls.load(std::memory_order_relaxed)};}
        return out;
    }
};
// Normal Play does not allocate this table. The caller's existing diagnostic
// gate is checked before even initializing the optional owner.
inline UniformCallerTable<>* UniformCallerObservation(bool diagnostics){
    if(!diagnostics)return nullptr;
    static auto table=[]()->std::unique_ptr<UniformCallerTable<>>{
        const char* value=std::getenv("TEMP_RECOMP_UNIFORM_CALLERS");
        if(!value||std::strcmp(value,"1"))return {};
        return std::make_unique<UniformCallerTable<>>();
    }();
    return table.get();
}
} // namespace temp_recomp
