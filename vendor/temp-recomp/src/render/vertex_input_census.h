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
// Carried forward from the project's bundled runtime/gpu/vertex_input_census.h.
// Optional producer-input census. No game/source addresses or rendering policy.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace temp_recomp {
struct VertexInputRefusal {std::atomic<uint64_t> key{0},calls{0},ns{0};};
struct VertexInputCensus {
    // Three disjoint buckets: raw, CPU-converted other, CPU-converted all rows22
    // with no retained current attributes. Count, elapsed ns, vertices, bytes.
    inline static std::array<std::atomic<uint64_t>,12> values{};
    inline static std::array<VertexInputRefusal,64> refusals{};
    inline static std::array<std::atomic<uint64_t>,4> missing{}; // unknown/full:count/ns
    inline static thread_local uint64_t last_refusal=0;
    static void ResetRefusal(){last_refusal=0;}
    static void Refused(uint32_t type,uint32_t stride){last_refusal=(uint64_t(type)<<32)|stride;}

    static bool Enabled(){
        static const bool enabled=[] {
            const char*value=std::getenv("TEMP_RECOMP_TRACE_VERTEX_INPUTS");
            if(!value||!std::strcmp(value,"0"))return false;
            if(!std::strcmp(value,"1"))return true;
            throw std::invalid_argument("TEMP_RECOMP_TRACE_VERTEX_INPUTS must be0or1");
        }();
        return enabled;
    }
    static void Add(unsigned bucket,uint64_t ns,uint64_t vertices,uint64_t bytes){
        values[bucket].fetch_add(1,std::memory_order_relaxed);
        values[3+bucket].fetch_add(ns,std::memory_order_relaxed);
        values[6+bucket].fetch_add(vertices,std::memory_order_relaxed);
        values[9+bucket].fetch_add(bytes,std::memory_order_relaxed);
        if(!bucket)return;
        if(!last_refusal){missing[0].fetch_add(1,std::memory_order_relaxed);missing[1].fetch_add(ns,std::memory_order_relaxed);return;}
        for(auto&entry:refusals){
            uint64_t key=entry.key.load(std::memory_order_acquire);
            if(!key){uint64_t empty=0;entry.key.compare_exchange_strong(empty,last_refusal,std::memory_order_acq_rel);key=entry.key.load(std::memory_order_acquire);}
            if(key==last_refusal){entry.calls.fetch_add(1,std::memory_order_relaxed);entry.ns.fetch_add(ns,std::memory_order_relaxed);return;}
        }
        missing[2].fetch_add(1,std::memory_order_relaxed);missing[3].fetch_add(ns,std::memory_order_relaxed);
    }
};
}
