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
// Carried forward from the project's bundled runtime/gpu/geometry_source_cache.h.
// Exact native input reuse. Single producer;the renderer publishes immutable
// GPU versions concurrently. No borrowed or persistent CPU vertex-byte cache.
#pragma once
#include "../runtime/core/host_memory_writes.h"
#include "native_geometry/record.h"
#include "native_vertex_fetch.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <xmmintrin.h>
// Reuse the existing vendored integer hash;no runtime dependency or allocation.
#ifndef XXH_INLINE_ALL
#define TEMP_GEOMETRY_UNDEF_XXH_INLINE
#define XXH_INLINE_ALL
#endif
#if __has_include("../../vendor/xbox-dependencies/contrib/xxhash/xxhash.h")
#include "../../vendor/xbox-dependencies/contrib/xxhash/xxhash.h"
#else
#include "../../vendor/xbox-xbe-recomp/contrib/xxhash/xxhash.h"
#endif
#ifdef TEMP_GEOMETRY_UNDEF_XXH_INLINE
#undef XXH_INLINE_ALL
#undef TEMP_GEOMETRY_UNDEF_XXH_INLINE
#endif
namespace temp_recomp {
// Replaying decoded input effects is safe only with masked SSE exceptions.
// Keep incoming status and add only flags raised by this input operation.
class GeometryInputFpScope {
    uint32_t saved_=_mm_getcsr();bool finished_=false;
public:
    static bool Reusable(){return (_mm_getcsr()&0x1f80u)==0x1f80u;}
    GeometryInputFpScope(){_mm_setcsr(saved_&~0x3fu);}
    uint32_t Finish(){const auto raised=_mm_getcsr()&0x3fu;_mm_setcsr(saved_|raised);finished_=true;return raised;}
    ~GeometryInputFpScope(){if(!finished_)_mm_setcsr(saved_|(_mm_getcsr()&0x3fu));}
};
struct GeometryInputEffects {uint16_t written=0;std::array<std::array<float,4>,16>values{};uint32_t fp_flags=0;};
class GeometrySourceCache {
    struct Entry {
        std::vector<uint32_t>key;std::vector<uint16_t>indices;std::shared_ptr<const SourceVersionProof>proof;
        std::shared_ptr<const GeometryPublication>publication;std::weak_ptr<const GeometryRecord>cpu;
        std::shared_ptr<const GeometryRecord>gpu;GeometryInputEffects effects;size_t source_bytes=0;GeometryBacking backing;
        size_t Bytes()const{return key.capacity()*4+indices.capacity()*2+(proof?proof->MetadataBytes():0)+(publication?sizeof(GeometryPublication):0)+(gpu?gpu->Bytes()-gpu->Resource()->ProducerBytes():0);}
    };
    std::vector<Entry>entries_;GeometryRetentionBudget budget_;
    static uint64_t ReferenceHash(std::span<const uint32_t>key,std::span<const uint16_t>indices){
        uint64_t h=14695981039346656037ull;auto add=[&](uint32_t v){for(unsigned n=0;n<4;++n){h^=uint8_t(v>>(n*8));h*=1099511628211ull;}};
        add(uint32_t(key.size()));for(auto v:key)add(v);add(uint32_t(indices.size()));for(auto v:indices)add(v);return h;
    }
    static uint64_t Hash(std::span<const uint32_t>key,std::span<const uint16_t>indices){
        // Keep the rejected legacy trial's bucket policy unchanged. The new
        // path still compares complete keys/indices after the hash lookup.
        if(!ProducerEnabled())return ReferenceHash(key,indices);
        static const bool reference=[] {const char*v=std::getenv("TEMP_RECOMP_PRODUCER_HASH_REFERENCE");
            if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
            throw std::invalid_argument("TEMP_RECOMP_PRODUCER_HASH_REFERENCE must be0or1");}();
        if(reference)return ReferenceHash(key,indices);
        const auto seed=XXH3_64bits(key.data(),key.size_bytes());
        return XXH3_64bits_withSeed(indices.data(),indices.size_bytes(),seed);
    }
    void Drop(Entry&e){budget_.Release(e.backing,e.Bytes());e=Entry{};metadata.store(budget_.Bytes(),std::memory_order_relaxed);}
public:
    enum Metric:unsigned {Reads,CpuHits,GpuHits,Empty,Collision,Changed,Expired,Unqualified,BudgetRefused,Stored,AvoidedBytes,MetricCount};
    inline static std::array<std::atomic<uint64_t>,MetricCount>metrics{};inline static std::atomic<uint64_t>metadata{0};
    static unsigned Mode(){static const unsigned mode=[]{
        auto option=[](const char*name){const char*v=std::getenv(name);if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;throw std::invalid_argument(std::string(name)+" must be0or1");};
        const bool legacy=option("TEMP_RECOMP_NATIVE_GEOMETRY_REUSE"),producer=option("TEMP_RECOMP_NATIVE_PRODUCER_GEOMETRY_REUSE");
        if(legacy&&producer)throw std::invalid_argument("Geometry reuse trials are mutually exclusive");
        return legacy?1u:producer?2u:0u;}();return mode;}
    static bool Enabled(){return Mode()==1;}
    static bool ProducerEnabled(){return Mode()==2;}
    struct Hit {std::shared_ptr<const GeometryRecord>geometry;const GeometryInputEffects*effects=nullptr;explicit operator bool()const{return bool(geometry);}};
    explicit GeometrySourceCache(size_t slots=4096,size_t budget=8u<<20):entries_(slots),budget_(budget,entries_.capacity()*sizeof(Entry),slots){}
    static bool Eligible(std::span<const uint32_t>key,std::span<const uint16_t>indices,const void*source,size_t bytes){return source&&bytes&&bytes<=(8u<<20)&&key.size()<=512&&indices.size()<=8192;}
    // Includes whole retained producer allocations,not only metadata or slices.
    size_t MetadataBytes()const{return budget_.Bytes();}
    void Clear(){for(auto&e:entries_)Drop(e);}
    Hit Find(std::span<const uint32_t>key,std::span<const uint16_t>indices,const void*source,size_t bytes){
        ++metrics[Reads];if(!Eligible(key,indices,source,bytes)){++metrics[Unqualified];return{};}auto&e=entries_[Hash(key,indices)%entries_.size()];
        if(!e.proof){++metrics[Empty];return{};}
        if(!std::equal(key.begin(),key.end(),e.key.begin(),e.key.end())||!std::equal(indices.begin(),indices.end(),e.indices.begin(),e.indices.end())){++metrics[Collision];return{};}
        if(!e.proof->Unchanged(source,bytes)){++metrics[Changed];Drop(e);return{};}
        if(e.gpu&&!e.gpu->Resource()->Valid()){++metrics[Expired];Drop(e);return{};}
        if(!e.gpu)if(auto resource=e.publication->Resource();resource&&resource->Valid()){
            auto gpu=std::make_shared<const GeometryRecord>(resource);auto backing=resource->ProducerBacking();
            const bool priced=!resource->ProducerBytes()||(backing.owner&&backing.bytes>=resource->ProducerBytes());
            if(priced&&budget_.Retain(backing,gpu->Bytes()-resource->ProducerBytes())){e.backing=std::move(backing);e.gpu=std::move(gpu);metadata.store(budget_.Bytes(),std::memory_order_relaxed);}else{++metrics[BudgetRefused];++metrics[GpuHits];metrics[AvoidedBytes]+=e.source_bytes;return{std::move(gpu),&e.effects};}
        }
        if(e.gpu){++metrics[GpuHits];metrics[AvoidedBytes]+=e.source_bytes;return{e.gpu,&e.effects};}
        if(auto cpu=e.cpu.lock()){++metrics[CpuHits];metrics[AvoidedBytes]+=e.source_bytes;return{std::move(cpu),&e.effects};}
        ++metrics[Expired];Drop(e);return{};
    }
    bool Store(std::span<const uint32_t>key,std::span<const uint16_t>indices,const void*source,size_t bytes,std::shared_ptr<const SourceVersionProof>proof,const std::shared_ptr<const GeometryRecord>&geometry,const GeometryInputEffects&effects){
        if(!Eligible(key,indices,source,bytes)||!proof||!geometry||!geometry->IsGeometryCore()||(effects.fp_flags&~0x3fu)||!proof->Unchanged(source,bytes)){++metrics[Unqualified];return false;}
        Entry next;
        if(auto resource=geometry->Resource()){
            next.backing=resource->ProducerBacking();
            if(!resource->Valid()||!resource->ProducerBytes()||!next.backing.owner||next.backing.bytes<resource->ProducerBytes()){++metrics[Unqualified];return false;}
            next.gpu=geometry;
        }else{
            if(!geometry->Publication()){++metrics[Unqualified];return false;}
            next.publication=geometry->Publication();next.cpu=geometry;
        }
        next.key.assign(key.begin(),key.end());next.indices.assign(indices.begin(),indices.end());next.proof=std::move(proof);next.effects=effects;next.source_bytes=geometry->Resource()?geometry->Resource()->ProducerBytes():geometry->Bytes();
        auto&e=entries_[Hash(key,indices)%entries_.size()];
        // Retire this slot before admission;refusal remains an ordinary native
        // draw. No retained allocation or required GPU work is released early.
        Drop(e);
        if(!budget_.Retain(next.backing,next.Bytes())){++metrics[BudgetRefused];return false;}
        e=std::move(next);metadata.store(budget_.Bytes(),std::memory_order_relaxed);++metrics[Stored];return true;
    }
};
}
