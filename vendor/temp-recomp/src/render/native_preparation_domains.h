// Fixed-size runtime resolution of compiler-proven preparation memory domains.
// No source decoder,allocation,publication or ownership acquisition at runtime.
#pragma once
#include "native_constant_batch_plan.h"
namespace temp_recomp {
struct NativePreparationDomain {int32_t root;int64_t offset;uint32_t bytes;uint8_t access;};
struct NativePreparationDomains {
    std::array<NativeBatchSpan,8>read{},write{};uint32_t read_count=0,write_count=0,readable_writes=0;
    auto Reads()const{return std::span(read.data(),read_count);}
    auto Writes()const{return std::span(write.data(),write_count);}
    // Reuse checked addresses; preserve read permission on mixed write spans.
    bool Covers(uint32_t address,uint32_t bytes,uint8_t access)const {
        if(!bytes||!access||access>3)return false;
        const uint64_t end=uint64_t(address)+bytes;
        auto contains=[&](NativeBatchSpan p){return p.address<=address&&end<=uint64_t(p.address)+p.bytes;};
        if(access==1)for(auto p:Reads())if(contains(p))return true;
        for(uint32_t i=0;i<write_count;++i)if((!(access&1)||(readable_writes&(1u<<i)))&&contains(write[i]))return true;
        return false;
    }
};
// Compiler metadata must include all caller/helper accesses and primitive
// frame/source domains. Mixed read/write spans enter the write set;original
// order must remain intact. Stable backing,code identity,FP masks and serialized
// primitive device/arena/publication admission are still caller obligations.
inline std::optional<NativePreparationDomains>ResolveNativePreparationDomains(
    const std::array<uint32_t,8>&roots,std::span<const NativePreparationDomain>domains){
    if(domains.empty()||domains.size()>16)return {};
    NativePreparationDomains out;
    for(auto d:domains){
        if(d.root< -1||d.root>=8||!d.bytes||!d.access||d.access>3||d.offset< -int64_t(UINT32_MAX)||d.offset>UINT32_MAX)return {};
        const int64_t address=(d.root==-1?0:roots[d.root])+d.offset;
        if(address<0||address>UINT32_MAX||uint64_t(address)+d.bytes>UINT32_MAX)return {};
        NativeBatchSpan span{uint32_t(address),d.bytes};
        if(d.access&2){if(out.write_count==out.write.size())return {};if(d.access&1)out.readable_writes|=1u<<out.write_count;out.write[out.write_count++]=span;}
        else {if(out.read_count==out.read.size())return {};out.read[out.read_count++]=span;}
    }
    return out;
}
} // namespace temp_recomp
