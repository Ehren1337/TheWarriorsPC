// Resource-owned CPU SRV storage. No resource references or image buffers.
// The pool must outlive its views; serialized renderer access is required.
#pragma once
#include "d3d12_srv_table.h"
#include <array>
#include <cassert>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
namespace temp_recomp {
class D3D12SrvSource;
class D3D12SrvSourcePool {
    friend class D3D12SrvSource;
    friend void CopySrvSourceTable(D3D12SrvSourcePool&, D3D12_CPU_DESCRIPTOR_HANDLE,
        D3D12SrvSource* const*, ID3D12Resource* const*, const D3D12_SHADER_RESOURCE_VIEW_DESC*);
    static constexpr uint32_t none=UINT32_MAX;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    struct Page {
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
        D3D12_CPU_DESCRIPTOR_HANDLE start;
    };
    std::vector<Page> pages_;
    std::vector<uint32_t> links_;
    uint32_t page_size_,increment_,free_=none,active_=0;
    uint32_t Acquire(){
        if(free_==none){
            if(links_.size()>UINT32_MAX-page_size_)throw std::length_error("CPU SRV source slot overflow");
            D3D12_DESCRIPTOR_HEAP_DESC desc{};desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;desc.NumDescriptors=page_size_;
            Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> page;
            const HRESULT result=device_->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&page));
            if(FAILED(result))throw std::runtime_error("CPU SRV source heap allocation failed");
            const uint32_t base=uint32_t(links_.size());links_.resize(size_t(base)+page_size_);
            const auto start = page->GetCPUDescriptorHandleForHeapStart();
            try {
                pages_.push_back({std::move(page), start});
            } catch (...) {
                links_.resize(base);
                throw;
            }
            for(uint32_t i=0;i<page_size_;++i)links_[base+i]=i+1<page_size_?base+i+1:none;
            free_=base;
        }
        const uint32_t slot=free_;free_=links_[slot];links_[slot]=none;++active_;return slot;
    }
    void Release(uint32_t slot)noexcept{
        assert(slot<links_.size()&&active_);links_[slot]=free_;free_=slot;--active_;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Handle(uint32_t slot)const{
        const auto& page = pages_[slot / page_size_];
        return {page.start.ptr + size_t(slot % page_size_) * increment_};
    }
public:
    uint64_t creates=0,copies=0;
    explicit D3D12SrvSourcePool(ID3D12Device*device,uint32_t page_size=128):device_(device),page_size_(page_size),increment_(0){
        if(!device||!page_size||page_size>65536)throw std::invalid_argument("Invalid CPU SRV source pool");
        increment_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    D3D12SrvSourcePool(const D3D12SrvSourcePool&)=delete;
    D3D12SrvSourcePool&operator=(const D3D12SrvSourcePool&)=delete;
    ~D3D12SrvSourcePool(){assert(active_==0);}
    ID3D12Device*Device()const{return device_.Get();}
    uint32_t Active()const{return active_;}
    size_t Capacity()const{return links_.size();}
    size_t Pages()const{return pages_.size();}
};
// Each active stage owns a separate slot, so a table with distinct views of
// the same resource can be copied without overwriting an earlier descriptor.
class D3D12SrvSource {
    static constexpr unsigned StageCount = 4;
    struct Entry {SrvKey key{};uint32_t slot=UINT32_MAX;};
    Entry first_;
    unsigned first_stage_ = 0;
    using ExtraStages = std::array<Entry, StageCount - 1>;
    std::unique_ptr<ExtraStages> extra_;
    D3D12SrvSourcePool*pool_=nullptr;
    ID3D12Resource*resource_=nullptr; // borrowed from the enclosing resource owner
public:
    D3D12SrvSource()=default;
    D3D12SrvSource(const D3D12SrvSource&)noexcept{}
    D3D12SrvSource&operator=(const D3D12SrvSource&other)noexcept{if(this!=&other)Reset();return *this;}
    D3D12SrvSource(D3D12SrvSource&&other)noexcept{*this=std::move(other);}
    D3D12SrvSource&operator=(D3D12SrvSource&&other)noexcept{
        if (this != &other) {
            Reset();
            first_ = std::exchange(other.first_, {});
            first_stage_ = other.first_stage_;
            extra_ = std::move(other.extra_);
            pool_ = std::exchange(other.pool_, nullptr);
            resource_ = std::exchange(other.resource_, nullptr);
        }
        return *this;
    }
    ~D3D12SrvSource(){Reset();}
    void Reset()noexcept{
        if (pool_) {
            pool_->Release(first_.slot);
            if (extra_)
                for (const auto& entry : *extra_)
                    if (entry.slot != UINT32_MAX) pool_->Release(entry.slot);
        }
        first_ = {};
        extra_.reset();
        pool_ = nullptr;
        resource_ = nullptr;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Get(D3D12SrvSourcePool& pool, unsigned stage, ID3D12Resource* resource,
                                    const D3D12_SHADER_RESOURCE_VIEW_DESC& view) {
        SrvKey key;
        if (stage >= StageCount || !MakeSrvKey(view, key))
            throw std::invalid_argument("Unsupported CPU SRV source description");
        return pool.Handle(Resolve(pool, stage, resource, view, key));
    }
private:
    friend void CopySrvSourceTable(D3D12SrvSourcePool&, D3D12_CPU_DESCRIPTOR_HANDLE,
        D3D12SrvSource* const*, ID3D12Resource* const*, const D3D12_SHADER_RESOURCE_VIEW_DESC*);

    Entry& StageEntry(unsigned stage) {
        if (!pool_) first_stage_ = stage;
        if (stage == first_stage_) return first_;
        // Most sources need one stage. Secondary slots are lazy and always
        // keep the same index for the lifetime of the first descriptor.
        if (!extra_) extra_ = std::make_unique<ExtraStages>();
        return (*extra_)[stage - unsigned(stage > first_stage_)];
    }

    uint32_t Resolve(D3D12SrvSourcePool& pool, unsigned stage,
        ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC& view, const SrvKey& key) {
        if (pool_ && (pool_ != &pool || resource_ != resource)) Reset();
        auto& entry = StageEntry(stage);
        if (pool_ && entry.slot != UINT32_MAX && entry.key == key) return entry.slot;
        const uint32_t slot = entry.slot == UINT32_MAX ? pool.Acquire() : entry.slot;
        const auto handle = pool.Handle(slot);
        pool.Device()->CreateShaderResourceView(resource, &view, handle);
        ++pool.creates;
        entry = {key, slot};
        pool_ = &pool;
        resource_ = resource;
        return slot;
    }
};
// Copy one four-view table in a single native driver call. Source ranges are
// CPU-only;destination allocation/fence ownership stays with the caller.
inline void CopySrvSourceTable(D3D12SrvSourcePool& pool, D3D12_CPU_DESCRIPTOR_HANDLE destination,
    D3D12SrvSource* const* owners, ID3D12Resource* const* resources,
    const D3D12_SHADER_RESOURCE_VIEW_DESC* views) {
    if (!destination.ptr || !owners || !resources || !views)
        throw std::invalid_argument("Invalid CPU SRV source table");
    std::array<SrvKey, 4> keys;
    std::array<unsigned, 4> first_stage{0, 1, 2, 3};
    for (unsigned i = 0; i < keys.size(); ++i) {
        if (!owners[i]) throw std::invalid_argument("Unsupported CPU SRV source table");
        for (unsigned j = 0; j < i; ++j) {
            if (owners[i] != owners[j]) continue;
            if (resources[i] != resources[j])
                throw std::invalid_argument("CPU SRV owner used for different resources in one table");
            // An earlier identical description has passed view validation.
            if (std::memcmp(views + i, views + j, sizeof(*views)) == 0) {
                first_stage[i] = first_stage[j];
                break;
            }
        }
        if (first_stage[i] == i && !MakeSrvKey(views[i], keys[i]))
            throw std::invalid_argument("Unsupported CPU SRV source table");
    }
    // Keep distinct views in different stage slots. Identical views can read
    // the same CPU descriptor because the copy publishes four independent
    // destination descriptors before any source slot is reused.
    std::array<uint32_t, 4> slots;
    for (unsigned i = 0; i < slots.size(); ++i) {
        const unsigned first = first_stage[i];
        slots[i] = first == i ? owners[i]->Resolve(pool, i, resources[i], views[i], keys[i]) : slots[first];
    }

    constexpr UINT count = static_cast<UINT>(slots.size());
    constexpr auto heap_type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    if (slots[1] == slots[0] + 1 && slots[2] == slots[0] + 2 && slots[3] == slots[0] + 3 &&
        slots[0] / pool.page_size_ == slots[3] / pool.page_size_) {
        pool.Device()->CopyDescriptorsSimple(count, destination, pool.Handle(slots[0]), heap_type);
    } else {
        const D3D12_CPU_DESCRIPTOR_HANDLE source[] = {
            pool.Handle(slots[0]), pool.Handle(slots[1]), pool.Handle(slots[2]), pool.Handle(slots[3])};
        pool.Device()->CopyDescriptors(1, &destination, &count, count, source, nullptr, heap_type);
    }
    ++pool.copies;
}
static_assert(sizeof(D3D12SrvSource) <= 80);
} // namespace temp_recomp
