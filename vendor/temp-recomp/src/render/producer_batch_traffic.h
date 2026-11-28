// Bounded diagnostic labels/counts only. IDs are opaque; never dereferenced.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
namespace temp_recomp {
struct ProducerBatchTrafficRow {uint32_t site=0,planned_calls=0;uint64_t entries=0;};
template<unsigned Capacity=64> class ProducerBatchTraffic {
    static_assert(Capacity&&!(Capacity&(Capacity-1)));
    struct Cell {std::atomic<uint64_t> key{0},entries{0};};
    std::array<Cell,Capacity> cells_{};
    std::atomic<uint64_t> overflow_{0},invalid_{0};
public:
    struct Snapshot {std::array<ProducerBatchTrafficRow,Capacity> rows{};uint64_t overflow=0,invalid=0;};
    void Record(uint32_t site,uint32_t planned_calls) {
        if(planned_calls<2||planned_calls>32){invalid_.fetch_add(1,std::memory_order_relaxed);return;}
        const uint64_t key=uint64_t(site)<<32|planned_calls;
        const unsigned start=(site^(site>>6)^(planned_calls*0x9e3779b9u))&(Capacity-1);
        for(unsigned n=0;n<Capacity;++n){
            auto& cell=cells_[(start+n)&(Capacity-1)];
            uint64_t found=cell.key.load(std::memory_order_relaxed);
            if(found==key||(!found&&cell.key.compare_exchange_strong(found,key,std::memory_order_acq_rel,std::memory_order_relaxed))||found==key){
                cell.entries.fetch_add(1,std::memory_order_relaxed);return;
            }
        }
        overflow_.fetch_add(1,std::memory_order_relaxed);
    }
    // Keys persist for this process. Separate counters are sampled independently:
    // a concurrent entry may appear in the next interval, never both or neither.
    Snapshot Take() {
        Snapshot out;
        for(unsigned n=0;n<Capacity;++n){
            const uint64_t key=cells_[n].key.load(std::memory_order_acquire);
            if(key)out.rows[n]={uint32_t(key>>32),uint32_t(key),cells_[n].entries.exchange(0,std::memory_order_relaxed)};
        }
        out.overflow=overflow_.exchange(0,std::memory_order_relaxed);
        out.invalid=invalid_.exchange(0,std::memory_order_relaxed);return out;
    }
};
inline ProducerBatchTraffic<> g_native_attribute_batch_traffic;
} // namespace temp_recomp
