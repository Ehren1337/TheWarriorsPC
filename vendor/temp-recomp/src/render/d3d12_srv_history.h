// Bounded native descriptor-table reuse within one caller-owned heap epoch.
// Caller owns GPU completion and must invalidate on list reset/heap replacement.
// Resources stay referenced until eviction/invalidation; no image allocation.
#pragma once
#include "d3d12_srv_table.h"
#include <limits>
#include <stdexcept>
#include <vector>
#include <cstring>
namespace temp_recomp {
// Legacy "1" keeps the existing 16-table experiment. Wider retention is
// an explicit selection; invalid requests never silently change policies.
inline uint32_t NativeSrvHistoryCapacity(const char* value) {
    if(!value || !*value || !std::strcmp(value,"0"))return 0;
    if(!std::strcmp(value,"1") || !std::strcmp(value,"16"))return 16;
    if(!std::strcmp(value,"64"))return 64;
    throw std::invalid_argument("TEMP_RECOMP_SRV_HISTORY must be 0, 1, 16 or 64");
}
class D3D12SrvHistory {
    struct Entry {
        std::array<SrvKey,4> keys{};
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>,4> resources;
        uint64_t used=0;
        uint32_t slot=0;
        bool valid=false;
    };
    static constexpr uint32_t maximum_=64, default_capacity_=16;
    static uint32_t CheckedCapacity(uint32_t capacity) {
        if (!capacity || capacity>maximum_) throw std::invalid_argument("Invalid native SRV history capacity");
        return capacity;
    }
    std::vector<Entry> entries_;
    uint64_t clock_=0;
    uint32_t capacity_=default_capacity_,last_=0;
    uint64_t Stamp() {
        if(++clock_==0){for(auto&e:entries_)e.used=0;clock_=1;}
        return clock_;
    }
    bool Matches(uint32_t i,ID3D12Resource*const* resources,const std::array<SrvKey,4>&keys)const {
        const auto&e=entries_[i];if(!e.valid)return false;
        for(unsigned s=0;s<4;++s)if(e.resources[s].Get()!=resources[s])return false;
        return e.keys==keys;
    }
    static bool SameView(const SrvKey&key,const D3D12_SHADER_RESOURCE_VIEW_DESC&view){
        if(view.ViewDimension!=D3D12_SRV_DIMENSION_TEXTURE2D){SrvKey current;return MakeSrvKey(view,current)&&current==key;}
        return key[0]==uint32_t(view.Format)&&key[1]==uint32_t(view.ViewDimension)&&
            key[2]==view.Shader4ComponentMapping&&key[3]==view.Texture2D.MostDetailedMip&&
            key[4]==view.Texture2D.MipLevels&&key[5]==view.Texture2D.PlaneSlice&&
            key[6]==std::bit_cast<uint32_t>(view.Texture2D.ResourceMinLODClamp);
    }
    bool MatchesLast(ID3D12Resource*const*resources,const D3D12_SHADER_RESOURCE_VIEW_DESC*views)const{
        const auto&e=entries_[last_];if(!e.valid)return false;
        for(unsigned i=0;i<4;++i)if(e.resources[i].Get()!=resources[i])return false;
        for(unsigned i=0;i<4;++i)if(!SameView(e.keys[i],views[i]))return false;
        return true;
    }
public:
    using Result=D3D12SrvTable::Result;
    explicit D3D12SrvHistory(uint32_t capacity=default_capacity_)
        :entries_(CheckedCapacity(capacity)),capacity_(capacity) {}
    uint32_t Capacity()const noexcept{return capacity_;}
    size_t MetadataBytes()const noexcept{return sizeof(*this)+entries_.capacity()*sizeof(Entry);}
    void Invalidate(){
        for(auto&e:entries_){e.valid=false;e.used=0;for(auto&r:e.resources)r.Reset();}
        clock_=0;last_=0;
    }
    template<class Device,class Allocate,class Handle>
    Result GetOrCreate(Device* device,ID3D12Resource*const* resources,
                       const D3D12_SHADER_RESOURCE_VIEW_DESC* views,bool enabled,
                       Allocate allocate,Handle handle){
        auto create=[&](){
            const uint32_t slot=allocate(4);
            for(unsigned s=0;s<4;++s)device->CreateShaderResourceView(resources[s],views+s,handle(slot+s));
            return Result{slot,false};
        };
        if(!enabled){Invalidate();return create();}
        if(MatchesLast(resources,views)){entries_[last_].used=Stamp();return {entries_[last_].slot,true};}
        std::array<SrvKey,4> keys{};bool cacheable=true;
        for(unsigned s=0;s<4;++s)cacheable=MakeSrvKey(views[s],keys[s])&&cacheable;
        if(cacheable){
            for(uint32_t i=0;i<capacity_;++i)if(i!=last_&&Matches(i,resources,keys)){
                last_=i;entries_[i].used=Stamp();return {entries_[i].slot,true};
            }
        }
        const auto result=create();
        if(!cacheable){Invalidate();return result;}
        // Allocation can replace the heap and invalidate this very cache. Select
        // the victim afterwards so no stale epoch bookkeeping is republished.
        uint32_t victim=0;uint64_t oldest=std::numeric_limits<uint64_t>::max();
        for(uint32_t i=0;i<capacity_;++i){
            if(!entries_[i].valid){victim=i;break;}
            if(entries_[i].used<oldest){oldest=entries_[i].used;victim=i;}
        }
        auto&e=entries_[victim];e.keys=keys;
        for(unsigned s=0;s<4;++s)e.resources[s]=resources[s];
        e.slot=result.slot;e.used=Stamp();e.valid=true;last_=victim;
        return result;
    }
};
static_assert(sizeof(D3D12SrvHistory)<=4096);
}
