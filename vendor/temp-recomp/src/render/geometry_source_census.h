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
// Carried forward from the project's bundled runtime/gpu/geometry_source_census.h.
// Optional, single-producer measurement of exactly repeated geometry inputs.
// Always executes assembly. Stores bounded keys/indices/version metadata only;
// it does not retain source/decoded vertices or skip required rendering work.
#pragma once
#include "../runtime/core/host_memory_writes.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>
namespace temp_recomp {
class GeometrySourceCensus {
    struct Entry {
        std::vector<uint32_t>key;std::vector<uint16_t>indices;
        std::shared_ptr<const SourceVersionProof>proof;
        size_t Bytes()const{return key.capacity()*sizeof(uint32_t)+indices.capacity()*sizeof(uint16_t)+(proof?proof->MetadataBytes():0);}
    };
    std::vector<Entry>entries_;size_t retained_=0,budget_;
    static uint64_t Hash(std::span<const uint32_t>key,std::span<const uint16_t>indices){
        uint64_t h=14695981039346656037ull;
        auto add=[&](uint32_t v){for(unsigned n=0;n<4;++n){h^=uint8_t(v>>(8*n));h*=1099511628211ull;}};
        add(uint32_t(key.size()));for(auto v:key)add(v);add(uint32_t(indices.size()));for(auto v:indices)add(v);return h;
    }
public:
    enum Metric:unsigned {Reads,Repeated,Cold,Collision,Changed,Uncertified,Ineligible,BudgetRefused,Nanoseconds,RepeatedNanoseconds,Bytes,RepeatedBytes,MetricCount};
    inline static std::array<std::atomic<uint64_t>,MetricCount>metrics{};
    inline static std::atomic<uint64_t>retained_metadata{0};
    static bool Enabled(){static const bool enabled=[] {
        const char*v=std::getenv("TEMP_RECOMP_TRACE_GEOMETRY_REUSE");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_TRACE_GEOMETRY_REUSE must be0or1");}();return enabled;}
    explicit GeometrySourceCensus(size_t slots=4096,size_t budget=8u<<20):entries_(slots),budget_(budget){
        if(!slots||entries_.capacity()*sizeof(Entry)>budget_)throw std::invalid_argument("Geometry census metadata budget");
        retained_=entries_.capacity()*sizeof(Entry);
    }
    size_t MetadataBytes()const{return retained_;}
    template<class Read>bool Observe(std::span<const uint32_t>key,std::span<const uint16_t>indices,const void*source,size_t bytes,Read&&read){
        metrics[Reads].fetch_add(1,std::memory_order_relaxed);
        if(!source||!bytes||bytes>(8u<<20)||key.size()>512||indices.size()>8192){
            metrics[Ineligible].fetch_add(1,std::memory_order_relaxed);std::forward<Read>(read)();return false;
        }
        auto&entry=entries_[Hash(key,indices)%entries_.size()];
        const bool same=entry.proof&&std::equal(key.begin(),key.end(),entry.key.begin(),entry.key.end())&&std::equal(indices.begin(),indices.end(),entry.indices.begin(),entry.indices.end());
        const bool repeated=same&&entry.proof->Unchanged(source,bytes);
        // The complete producer read is observed, including last-index carryover.
        // Checking only before assembly would not detect a write during that read.
        auto proof=CaptureHostSourceVersion(source,bytes,std::forward<Read>(read));
        if(!proof){metrics[Uncertified].fetch_add(1,std::memory_order_relaxed);return false;}
        metrics[repeated?Repeated:!entry.proof?Cold:!same?Collision:Changed].fetch_add(1,std::memory_order_relaxed);
        if(repeated){
            const auto old=entry.proof->MetadataBytes(),added=proof->MetadataBytes();
            if(added>budget_-(retained_-old)){metrics[BudgetRefused].fetch_add(1,std::memory_order_relaxed);return false;}
            retained_=retained_-old+added;entry.proof=std::move(proof);retained_metadata.store(retained_,std::memory_order_relaxed);return true;
        }
        Entry next;next.key.assign(key.begin(),key.end());next.indices.assign(indices.begin(),indices.end());next.proof=std::move(proof);
        const auto old=entry.Bytes(),added=next.Bytes();
        if(added>budget_-(retained_-old)){metrics[BudgetRefused].fetch_add(1,std::memory_order_relaxed);return false;}
        retained_=retained_-old+added;entry=std::move(next);retained_metadata.store(retained_,std::memory_order_relaxed);return false;
    }
    static void Cost(bool repeated,uint64_t ns,uint64_t bytes){
        metrics[Nanoseconds].fetch_add(ns,std::memory_order_relaxed);metrics[Bytes].fetch_add(bytes,std::memory_order_relaxed);
        if(repeated){metrics[RepeatedNanoseconds].fetch_add(ns,std::memory_order_relaxed);metrics[RepeatedBytes].fetch_add(bytes,std::memory_order_relaxed);}
    }
};
}
