// Immutable input geometry: owned CPU snapshots or native resource versions.
#pragma once
#include "resource.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <variant>
#include <utility>
namespace temp_recomp {
class GeometryRecord {
    // CPU vectors exist only in CPU snapshots. Native resources and dependency
    // wrappers retain no unused vertex/index/container bookkeeping.
    // Borrowed byte spans need no alignment: consumers copy/decode through byte
    // pointers. One exact-sized block avoids one allocation per stream/index.
    struct CpuStorage {gpu::Assembled mesh;std::unique_ptr<uint8_t[]>borrowed;};
    template<size_t>struct CpuAllocation;
    template<size_t>struct SharedAllocation;
    template<class Resource,size_t N>struct InlineAllocation;
    using Base=std::shared_ptr<const GeometryRecord>;
    using Native=std::shared_ptr<const GeometryResource>;
    using InlineNative=std::weak_ptr<const GeometryResource>;
    std::variant<CpuStorage*,Base,Native,InlineNative>storage_{static_cast<CpuStorage*>(nullptr)};
    std::unique_ptr<CpuStorage>owned_cpu_;
    bool allow_publication_=true;
    std::shared_ptr<const GeometryPublication>publication_;
    size_t bytes_=0;
    std::shared_ptr<const void> dependencies_;
    static size_t Alias(const void*pointer,size_t bytes,const void*base,size_t available){
        if(!pointer||!base)return SIZE_MAX;
        const auto p=reinterpret_cast<uintptr_t>(pointer),b=reinterpret_cast<uintptr_t>(base);
        return p>=b&&p-b<=available&&bytes<=available-(p-b)?size_t(p-b):SIZE_MAX;
    }
public:
    using SharedPayload=GeometryBacking;
private:
    std::span<const SharedPayload>shared_;
    std::unique_ptr<SharedPayload[]>owned_shared_;
    struct Coallocated{};
    template<size_t N=0,class Factory>static std::shared_ptr<const GeometryRecord>WithSharedStorage(size_t count,Factory&&factory){
        if(count==N)return factory.template operator()<N>();
        if constexpr(N<8)return WithSharedStorage<N+1>(count,std::forward<Factory>(factory));
        throw std::invalid_argument("Too many shared geometry payloads");
    }
public:
    static constexpr size_t DefaultLimit=64u*1024*1024;
private:
    void DescribeDependencies(size_t dependency_bytes,std::span<const SharedPayload>shared,std::span<SharedPayload>supplied={}){
        if(dependency_bytes&&!dependencies_&&shared.empty())throw std::invalid_argument("Missing native geometry dependencies");
        if(shared.size()>8)throw std::invalid_argument("Too many shared geometry payloads");
        if(!supplied.empty()&&supplied.size()!=shared.size())throw std::invalid_argument("Shared geometry storage extent differs");
        size_t described=0;
        for(size_t i=0;i<shared.size();++i){const auto&payload=shared[i];
            if(!payload.owner||!payload.owner.use_count()||!payload.bytes||payload.bytes>dependency_bytes||described>dependency_bytes-payload.bytes)
                throw std::invalid_argument("Invalid shared geometry payload footprint");
            for(size_t j=0;j<i;++j)if(!shared[j].owner.owner_before(payload.owner)&&!payload.owner.owner_before(shared[j].owner))
                throw std::invalid_argument("Duplicate shared geometry allocation");
            described+=payload.bytes;
        }
        // An opaque owner can hold the remaining bytes, which stay private
        // to this record. Without one, every dependency must be described.
        if(!shared.empty()&&described!=dependency_bytes&&!dependencies_)
            throw std::invalid_argument("Incomplete shared geometry payload footprint");
        if(shared.empty())return;
        if(supplied.empty()){owned_shared_=std::make_unique<SharedPayload[]>(shared.size());supplied={owned_shared_.get(),shared.size()};}
        std::copy(shared.begin(),shared.end(),supplied.begin());shared_=supplied;
    }
    // Only exact-capacity owned vectors can be adopted. Excess capacity remains
    // with the producer so ownership transfer cannot hide retained storage from
    // the existing byte limit and queue admission contract.
    void CaptureCpuData(const gpu::Assembled&source,gpu::Assembled*consume,size_t limit,size_t dependency_bytes,std::span<const SharedPayload>shared,bool residency,std::span<SharedPayload>supplied={}){
        auto&cpu=*std::get<CpuStorage*>(storage_);auto&mesh_=cpu.mesh;auto&borrowed_=cpu.borrowed;
        if(source.upload_resource)throw std::invalid_argument("Use native resource capture for producer geometry");
        DescribeDependencies(dependency_bytes,shared,supplied);
        if(residency)publication_=std::make_shared<const GeometryPublication>();
        if(!source.regs||!source.vertex_count||!source.buffer_count||source.buffer_count>16||
           uint8_t(source.topology)>uint8_t(gpu::Topology::Triangles)||
           (!source.index_count&&!source.draw_count)||source.draw_count>source.vertex_count)
            throw std::invalid_argument("Invalid native geometry record shape");
        auto reserve=[&](size_t n){if(n>limit||bytes_>limit-n)throw std::length_error("Native geometry record byte limit");bytes_+=n;};
        reserve(dependency_bytes);
        if(source.vertices.size()>SIZE_MAX/sizeof(float)||source.indices.size()>SIZE_MAX/sizeof(uint32_t))throw std::length_error("Native geometry record vector overflow");
        const auto*vertex_data=source.vertices.data();const size_t vertex_bytes=source.vertices.size()*sizeof(float);
        const auto*index_data=source.indices.data();const size_t owned_index_bytes=source.indices.size()*sizeof(uint32_t);
        reserve(vertex_bytes);reserve(owned_index_bytes);
        // Validate and price every input before taking producer ownership.
        for (unsigned active=source.regs; active; active &= active-1) {
            const auto& element = source.elements[std::countr_zero(active)];
            if (!element.format || element.buffer>=source.buffer_count ||
                element.offset>=source.buffers[element.buffer].bytes)
                throw std::invalid_argument("Invalid native geometry record element");
        }
        constexpr int borrowed_buffer = -1;
        constexpr int converted_buffer = -2;
        struct BufferPlan {
            size_t offset;
            int backing;
        };
        size_t borrowed_bytes=0;
        // Each active buffer receives a complete plan before it is used.
        std::array<BufferPlan,16> plan;
        uint32_t take_gathered = 0;
        const uint32_t allocated_gathered = consume ? source.gathered.AllocatedSlots() : 0;
        const auto buffers = std::span(source.buffers).first(source.buffer_count);
        for (uint32_t mask = allocated_gathered; mask; mask &= mask - 1) {
            const auto slot = std::countr_zero(mask);
            const auto& gathered = source.gathered[slot];
            if (gathered.empty() || gathered.capacity() != gathered.size()) continue;
            // A single view may own the whole allocation. The raw sparse
            // assembler can also split one allocation into adjacent views.
            const auto matches = [&](const auto& buffer) {
                return buffer.src == gathered.data() && buffer.bytes == gathered.size();
            };
            size_t used = 0;
            for (const auto& buffer : buffers) {
                if (buffer.src != gathered.data() + used || buffer.bytes > gathered.size() - used) break;
                used += buffer.bytes;
            }
            if (used == gathered.size() || std::any_of(buffers.begin(), buffers.end(), matches))
                take_gathered |= 1u << slot;
        }
        for (unsigned i=0; i<source.buffer_count; ++i) {
            const auto& buffer = source.buffers[i];
            if (!buffer.src || !buffer.bytes)
                throw std::invalid_argument("Missing native geometry record buffer");
            const auto converted = Alias(buffer.src, buffer.bytes, vertex_data, vertex_bytes);
            if (converted != SIZE_MAX) {
                plan[i] = {converted, converted_buffer};
                continue;
            }
            reserve(buffer.bytes);

            size_t offset = SIZE_MAX;
            int backing = borrowed_buffer;
            for (uint32_t slots = take_gathered; slots; slots &= slots - 1) {
                const auto slot = std::countr_zero(slots);
                const auto& gathered = source.gathered[slot];
                offset = Alias(buffer.src, buffer.bytes, gathered.data(), gathered.size());
                if (offset != SIZE_MAX) {
                    backing = slot;
                    break;
                }
            }
            if (backing == borrowed_buffer) {
                offset = borrowed_bytes;
                borrowed_bytes += buffer.bytes;
            }
            plan[i] = {offset, backing};
        }
        const size_t borrowed_index=borrowed_bytes;
        size_t index_bytes=0,index_offset=SIZE_MAX;
        if(source.index_count){
            const size_t width=source.index16?2:4;
            if(source.index_count>SIZE_MAX/width||!source.index_src)throw std::invalid_argument("Missing or overflowing native geometry indices");
            index_bytes=size_t(source.index_count)*width;index_offset=Alias(source.index_src,index_bytes,index_data,owned_index_bytes);
            if(index_offset==SIZE_MAX){reserve(index_bytes);borrowed_bytes+=index_bytes;}
        }
        // Budget and pointer/extent guards must precede payload/index reads.
        ValidateNativeVertexFetch(source);
        // Copy borrowed storage first. All guards and allocations that can fail
        // precede the noexcept moves; input aliases are rebound into this owner.
        if(borrowed_bytes)borrowed_.reset(new uint8_t[borrowed_bytes]);
        for (unsigned i=0; i<source.buffer_count; ++i) {
            if (plan[i].backing != borrowed_buffer) continue;
            const auto& buffer = source.buffers[i];
            std::memcpy(borrowed_.get()+plan[i].offset, buffer.src, buffer.bytes);
        }
        if(index_bytes&&index_offset==SIZE_MAX)std::memcpy(borrowed_.get()+borrowed_index,source.index_src,index_bytes);
        const bool take_vertices=consume&&source.vertices.capacity()==source.vertices.size();
        const bool take_indices=consume&&source.indices.capacity()==source.indices.size();
        if(!take_vertices)mesh_.vertices=source.vertices;
        if(!take_indices)mesh_.indices=source.indices;
        const bool adopt_slots = take_gathered && take_gathered == allocated_gathered;
        if (!adopt_slots) mesh_.gathered.Prepare(take_gathered);
        if(take_vertices)mesh_.vertices=std::move(consume->vertices);
        if(take_indices)mesh_.indices=std::move(consume->indices);
        if (adopt_slots) mesh_.gathered = std::move(consume->gathered);
        else for (uint32_t slots = take_gathered; slots; slots &= slots - 1) {
            const auto slot = std::countr_zero(slots);
            mesh_.gathered[slot] = std::move(consume->gathered[slot]);
        }
        mesh_.regs=source.regs;mesh_.vertex_count=source.vertex_count;mesh_.topology=source.topology;mesh_.strip=source.strip;mesh_.pretransformed=source.pretransformed;mesh_.native_fetch=source.native_fetch;mesh_.decode=source.decode;mesh_.elements=source.elements;mesh_.buffer_count=source.buffer_count;mesh_.index16=source.index16;mesh_.index_count=source.index_count;mesh_.draw_count=source.draw_count;mesh_.base_vertex=source.base_vertex;
        for(unsigned i=0;i<source.buffer_count;++i){
            const auto&b=source.buffers[i];const auto&entry=plan[i];const uint8_t*data;
            if (entry.backing == borrowed_buffer) data = borrowed_.get()+entry.offset;
            else if (entry.backing == converted_buffer)
                data = reinterpret_cast<const uint8_t*>(mesh_.vertices.data())+entry.offset;
            else data = mesh_.gathered[unsigned(entry.backing)].data()+entry.offset;
            mesh_.buffers[i]={data,b.bytes,b.stride};
        }
        if (source.unit_converted_inputs && !source.native_fetch && !source.decode && source.buffer_count == 1 &&
            plan[0].backing == converted_buffer && plan[0].offset == 0 && source.buffers[0].bytes == vertex_bytes &&
            source.buffers[0].stride == std::popcount(source.regs) * 16 &&
            vertex_bytes == size_t(source.vertex_count) * source.buffers[0].stride) {
            mesh_.unit_converted_inputs = source.unit_converted_inputs & source.regs;
        }
        if(index_bytes)mesh_.index_src=index_offset!=SIZE_MAX?reinterpret_cast<const uint8_t*>(mesh_.indices.data())+index_offset:borrowed_.get()+borrowed_index;
    }
    GeometryRecord(const gpu::Assembled&source,gpu::Assembled*consume,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool residency):dependencies_(std::move(dependencies)){
        auto cpu=std::make_unique<CpuStorage>();storage_=cpu.get();
        CaptureCpuData(source,consume,limit,dependency_bytes,shared,residency);owned_cpu_=std::move(cpu);
    }
    GeometryRecord(CpuStorage&cpu,const gpu::Assembled&source,gpu::Assembled*consume,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool residency,std::span<SharedPayload>supplied={}):storage_(&cpu),dependencies_(std::move(dependencies)){
        CaptureCpuData(source,consume,limit,dependency_bytes,shared,residency,supplied);
    }
public:
    // Both forms capture borrowed bytes. The rvalue form additionally takes
    // ownership of the assembler's already-owned vectors without copying them.
    // The caller relinquishes all mutable aliases to any transferred vectors.
    explicit GeometryRecord(const gpu::Assembled&source,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={},bool residency=false):GeometryRecord(source,nullptr,limit,std::move(dependencies),dependency_bytes,shared,residency){}
    explicit GeometryRecord(gpu::Assembled&&source,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={},bool residency=false):GeometryRecord(source,&source,limit,std::move(dependencies),dependency_bytes,shared,residency){}
    // Factories keep the CPU metadata and record in one shared allocation.
    static std::shared_ptr<const GeometryRecord>CaptureCpu(const gpu::Assembled&source,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={},bool residency=false);
    static std::shared_ptr<const GeometryRecord>CaptureCpu(gpu::Assembled&&source,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={},bool residency=false);
    static constexpr size_t CpuMetadataBytes(){return sizeof(GeometryRecord)+sizeof(CpuStorage);}
    // Resource-only geometry has no borrowed CPU input pointers. Debug/archive
    // consumers explicitly read back its immutable native version.
private:
    void DescribeNative(const GeometryResource& resource,size_t limit,size_t dependency_bytes,
                        std::span<const SharedPayload> shared,std::span<SharedPayload> supplied) {
        if (!resource.Valid()) throw std::invalid_argument("Missing or expired native geometry resource");
        DescribeDependencies(dependency_bytes,shared,supplied);
        const auto resource_bytes=resource.MetadataBytes();
        if(resource_bytes>limit||sizeof(*this)>limit-resource_bytes)throw std::length_error("Native geometry metadata limit");
        const auto metadata=sizeof(*this)+resource_bytes;
        if(dependency_bytes>limit-metadata)throw std::length_error("Native geometry metadata limit");
        const auto producer_bytes=resource.ProducerBytes();
        if(producer_bytes>limit-metadata-dependency_bytes)throw std::length_error("Native producer geometry byte limit");
        bytes_=metadata+dependency_bytes+producer_bytes;
    }
    GeometryRecord(Coallocated,std::shared_ptr<const GeometryResource>resource,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,std::span<SharedPayload>supplied):storage_(std::move(resource)),dependencies_(std::move(dependencies)){
        const auto&resource_=std::get<Native>(storage_);
        if(!resource_)throw std::invalid_argument("Missing or expired native geometry resource");
        DescribeNative(*resource_,limit,dependency_bytes,shared,supplied);
    }
    GeometryRecord(Coallocated,const GeometryResource& resource,size_t limit,size_t dependency_bytes,
                   std::span<const SharedPayload> shared,std::span<SharedPayload> supplied):storage_(InlineNative{}) {
        DescribeNative(resource,limit,dependency_bytes,shared,supplied);
    }
    // Per-draw image/state owners wrap an immutable geometry core without
    // duplicating its vertex bytes or retaining old textures in the input cache.
    GeometryRecord(Coallocated,std::shared_ptr<const GeometryRecord>base,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool allow_publication,std::span<SharedPayload>supplied):storage_(std::move(base)),allow_publication_(allow_publication),dependencies_(std::move(dependencies)){
        const auto&base_=std::get<Base>(storage_);
        if(!base_||std::holds_alternative<Base>(base_->storage_)||base_->dependencies_||!base_->shared_.empty())throw std::invalid_argument("Geometry core must not retain per-draw dependencies");
        DescribeDependencies(dependency_bytes,shared,supplied);const auto core=base_->Bytes();
        if(core>limit||sizeof(*this)>limit-core||dependency_bytes>limit-core-sizeof(*this))throw std::length_error("Geometry dependency wrapper limit");
        bytes_=core+sizeof(*this)+dependency_bytes;
    }
public:
    explicit GeometryRecord(Native resource,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={}):GeometryRecord(Coallocated{},std::move(resource),limit,std::move(dependencies),dependency_bytes,shared,{}){}
    explicit GeometryRecord(Base base,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool allow_publication=true):GeometryRecord(Coallocated{},std::move(base),limit,std::move(dependencies),dependency_bytes,shared,allow_publication,{}){}
    static Base CaptureResource(Native resource,size_t limit=DefaultLimit,std::shared_ptr<const void>dependencies={},size_t dependency_bytes=0,std::span<const SharedPayload>shared={});
    template<class Resource,class... Args>
    static Base CaptureInlineResource(size_t limit,size_t dependency_bytes,
                                      std::span<const SharedPayload> shared,Args&&... args);
    // Index views of a resource share its immutable input allocation and queue charge.
    Base SelectIndexView(uint32_t first,uint32_t count,size_t limit=DefaultLimit) const {
        if(dependencies_||std::holds_alternative<Base>(storage_))return {};
        const auto source=Resource();
        if(!source)return {};
        auto view=source->IndexView(first,count);
        if(!view)return {};
        size_t shared_bytes=0;
        for(const auto& payload:shared_)shared_bytes+=payload.bytes;
        return CaptureResource(std::move(view),limit,{},shared_bytes,shared_);
    }
    static Base CaptureDependencies(Base base,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool allow_publication=true);
    Native Resource()const noexcept{
        if(const auto*base=std::get_if<Base>(&storage_))return (*base)->Resource();
        if(const auto*resource=std::get_if<Native>(&storage_))return *resource;
        if(const auto*resource=std::get_if<InlineNative>(&storage_))return resource->lock();
        return {};
    }
    std::shared_ptr<const GeometryPublication>Publication()const noexcept{
        if(!allow_publication_)return {};if(const auto*base=std::get_if<Base>(&storage_))return (*base)->Publication();return publication_;
    }
    bool Converted()const noexcept{
        if(const auto*cpu=std::get_if<CpuStorage*>(&storage_))return !(*cpu)->mesh.vertices.empty();
        if(const auto*base=std::get_if<Base>(&storage_))return (*base)->Converted();
        if(const auto*resource=std::get_if<Native>(&storage_))return (*resource)->Storage().Converted();
        return std::get<InlineNative>(storage_).lock()->Storage().Converted();
    }
    std::shared_ptr<const GeometryRecord>Readback(size_t limit=DefaultLimit)const{
        if(const auto*base=std::get_if<Base>(&storage_))return (*base)->Readback(limit);
        if(const auto resource=Resource())return resource->Readback(limit);throw std::logic_error("CPU geometry does not need native readback");
    }
    GeometryRecord(const GeometryRecord&)=delete;
    GeometryRecord&operator=(const GeometryRecord&)=delete;
    GeometryRecord(GeometryRecord&&)=delete;
    GeometryRecord&operator=(GeometryRecord&&)=delete;
    const gpu::Assembled& View()const noexcept{
        if(const auto*cpu=std::get_if<CpuStorage*>(&storage_))return (*cpu)->mesh;
        if(const auto*base=std::get_if<Base>(&storage_))return (*base)->View();
        if(const auto*resource=std::get_if<Native>(&storage_))return (*resource)->Storage().Shape();
        return std::get<InlineNative>(storage_).lock()->Storage().Shape();
    }
    bool IsGeometryCore()const noexcept{return !std::holds_alternative<Base>(storage_)&&!dependencies_&&shared_.empty();}
    size_t Bytes()const noexcept{return bytes_;}
    std::span<const SharedPayload> SharedPayloads()const noexcept{return shared_;}
    size_t QueuePrivateBytes()const noexcept{
        if(shared_.empty())return bytes_;
        size_t shared=0;for(const auto&payload:shared_)shared+=payload.bytes;
        // Include the new footprint metadata in queue admission, not just pixels.
        return bytes_-shared+sizeof(shared_)+sizeof(owned_shared_)+shared_.size()*sizeof(SharedPayload);
    }
};
// Aliasing ownership keeps CPU metadata inline with the shared control block;
// the record dies before the CPU vectors it references. No second allocation.
template<size_t N>struct GeometryRecord::CpuAllocation {
    CpuStorage cpu;std::array<SharedPayload,N>shared;GeometryRecord record;
    CpuAllocation(const gpu::Assembled&source,gpu::Assembled*consume,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>payloads,bool residency):record(cpu,source,consume,limit,std::move(dependencies),dependency_bytes,payloads,residency,shared){}
};
template<>struct GeometryRecord::CpuAllocation<0> {
    CpuStorage cpu;GeometryRecord record;
    CpuAllocation(const gpu::Assembled&source,gpu::Assembled*consume,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>payloads,bool residency):record(cpu,source,consume,limit,std::move(dependencies),dependency_bytes,payloads,residency){}
};
template<size_t N>struct GeometryRecord::SharedAllocation {
    std::array<SharedPayload,N>shared;GeometryRecord record;
    SharedAllocation(Native resource,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>payloads):record(Coallocated{},std::move(resource),limit,std::move(dependencies),dependency_bytes,payloads,shared){}
    SharedAllocation(Base base,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>payloads,bool allow):record(Coallocated{},std::move(base),limit,std::move(dependencies),dependency_bytes,payloads,allow,shared){}
};
// Both interfaces share the control block. The inline record's weak alias
// avoids a cycle while Resource() still returns a real owning reference.
template<class Resource,size_t N>struct GeometryRecord::InlineAllocation {
    Resource resource;
    std::array<SharedPayload,N> shared;
    GeometryRecord record;
    template<class... Args>
    InlineAllocation(size_t limit,size_t bytes,std::span<const SharedPayload> payloads,Args&&... args)
        : resource(std::forward<Args>(args)...),record(Coallocated{},resource,limit,bytes,payloads,shared) {}
};
template<class Resource,class... Args>
GeometryRecord::Base GeometryRecord::CaptureInlineResource(size_t limit,size_t dependency_bytes,
    std::span<const SharedPayload> shared,Args&&... args) {
    return WithSharedStorage(shared.size(),[&]<size_t N>()->Base {
        auto owner=std::make_shared<InlineAllocation<Resource,N>>(limit,dependency_bytes,shared,std::forward<Args>(args)...);
        std::get<InlineNative>(owner->record.storage_)=Native(owner,std::addressof(owner->resource));
        const auto* record=std::addressof(owner->record);
        return {std::move(owner),record};
    });
}
inline std::shared_ptr<const GeometryRecord>GeometryRecord::CaptureCpu(const gpu::Assembled&source,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool residency){
    return WithSharedStorage(shared.size(),[&]<size_t N>()->Base{auto owner=std::make_shared<CpuAllocation<N>>(source,nullptr,limit,std::move(dependencies),dependency_bytes,shared,residency);const auto*record=&owner->record;return {std::move(owner),record};});
}
inline std::shared_ptr<const GeometryRecord>GeometryRecord::CaptureCpu(gpu::Assembled&&source,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool residency){
    return WithSharedStorage(shared.size(),[&]<size_t N>()->Base{auto owner=std::make_shared<CpuAllocation<N>>(source,&source,limit,std::move(dependencies),dependency_bytes,shared,residency);const auto*record=&owner->record;return {std::move(owner),record};});
}
inline std::shared_ptr<const GeometryRecord>GeometryRecord::CaptureResource(Native resource,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared){
    return WithSharedStorage(shared.size(),[&]<size_t N>()->Base{if constexpr(N==0)return std::make_shared<const GeometryRecord>(std::move(resource),limit,std::move(dependencies),dependency_bytes,shared);else{auto owner=std::make_shared<SharedAllocation<N>>(std::move(resource),limit,std::move(dependencies),dependency_bytes,shared);const auto*record=&owner->record;return {std::move(owner),record};}});
}
inline std::shared_ptr<const GeometryRecord>GeometryRecord::CaptureDependencies(Base base,size_t limit,std::shared_ptr<const void>dependencies,size_t dependency_bytes,std::span<const SharedPayload>shared,bool allow){
    return WithSharedStorage(shared.size(),[&]<size_t N>()->Base{if constexpr(N==0)return std::make_shared<const GeometryRecord>(std::move(base),limit,std::move(dependencies),dependency_bytes,shared,allow);else{auto owner=std::make_shared<SharedAllocation<N>>(std::move(base),limit,std::move(dependencies),dependency_bytes,shared,allow);const auto*record=&owner->record;return {std::move(owner),record};}});
}
inline std::shared_ptr<const GeometryRecord> CaptureGeometry(const gpu::Assembled&source,size_t limit=GeometryRecord::DefaultLimit){return source.upload_resource?std::make_shared<const GeometryRecord>(source.upload_resource,limit):GeometryRecord::CaptureCpu(source,limit);}
inline std::shared_ptr<const GeometryRecord> CaptureGeometry(gpu::Assembled&&source,size_t limit=GeometryRecord::DefaultLimit){return source.upload_resource?std::make_shared<const GeometryRecord>(std::move(source.upload_resource),limit):GeometryRecord::CaptureCpu(std::move(source),limit);}
inline std::shared_ptr<const GeometryRecord> CaptureGeometryForResidency(const gpu::Assembled&source,size_t limit=GeometryRecord::DefaultLimit){return source.upload_resource?std::make_shared<const GeometryRecord>(source.upload_resource,limit):GeometryRecord::CaptureCpu(source,limit,nullptr,0,std::span<const GeometryRecord::SharedPayload>{},true);}
inline std::shared_ptr<const GeometryRecord> CaptureGeometryForResidency(gpu::Assembled&&source,size_t limit=GeometryRecord::DefaultLimit){return source.upload_resource?std::make_shared<const GeometryRecord>(std::move(source.upload_resource),limit):GeometryRecord::CaptureCpu(std::move(source),limit,nullptr,0,std::span<const GeometryRecord::SharedPayload>{},true);}
} // namespace temp_recomp
