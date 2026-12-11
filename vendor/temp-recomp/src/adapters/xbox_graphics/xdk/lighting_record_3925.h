// Older CPU lighting storage. No allocation, source mutation or GPU completion.
#pragma once
#include "gpu/lighting.h"
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
namespace xdk {
struct LightingLayout3925 {
    static constexpr uint32_t device_bytes=0x2b90,material=0xb18;
    static constexpr uint32_t table=0x480,capacity=0x484,enabled=0x488;
    static constexpr uint32_t stride=0x90,flags=0x68,next=0x8c;
};
struct LightingLayout4134 {
    static constexpr uint32_t device_bytes=0x2ae0,material=0x9f0;
    static constexpr uint32_t table=0x390,capacity=0x394,enabled=0x398;
    static constexpr uint32_t stride=0x90,flags=0x68,next=0x8c;
};
struct LightingSnapshot3925 {
    gpu::Material material;
    std::optional<std::array<gpu::Light,8>> lights;
    uint32_t enabled=0;
};
// Original light publication selects the first eight enabled-list nodes, not
// the first eight API indices. The original CPU owns growth, relinking, default
// creation, derived direction/spot values and every allocation/reference.
template<class L=LightingLayout3925,class Memory>LightingSnapshot3925 CaptureLighting3925(uint32_t device,Memory&memory){
    static_assert(L::material+sizeof(gpu::Material)<=L::device_bytes);
    static_assert(L::table+4<=L::device_bytes && L::capacity+4<=L::device_bytes &&
                  L::enabled+4<=L::device_bytes);
    static_assert(sizeof(gpu::Light)<=L::stride && L::flags+4<=L::stride &&
                  L::next+4<=L::stride);
    memory.Require(device,L::device_bytes);
    LightingSnapshot3925 out;
    memory.Copy(device+L::material,&out.material,sizeof(out.material));
    auto node=memory.Read(device+L::enabled);
    if(!node)return out;
    auto& lights = out.lights.emplace();
    const auto table=memory.Read(device+L::table),capacity=memory.Read(device+L::capacity);
    const uint64_t end=uint64_t(table)+uint64_t(capacity)*L::stride;
    if(!table||!capacity||end>uint64_t(UINT32_MAX)+1)
        throw std::invalid_argument("Invalid older light table extent");
    std::array<uint32_t,8>seen{};
    for(unsigned slot=0;slot<lights.size()&&node;++slot){
        if(node<table||uint64_t(node)+L::stride>end||(node-table)%L::stride)
            throw std::invalid_argument("Older enabled light is outside its CPU table");
        for(unsigned prior=0;prior<slot;++prior)if(seen[prior]==node)
            throw std::invalid_argument("Older enabled light list cycles");
        seen[slot]=node;memory.Require(node,L::stride);
        if(!(memory.Read(node+L::flags)&1))
            throw std::invalid_argument("Older enabled light has no initialized source record");
        memory.Copy(node,&lights[slot],sizeof(gpu::Light));
        const auto type=uint32_t(lights[slot].type);
        if(type<1||type>3)throw std::invalid_argument("Unqualified older source light type");
        out.enabled|=1u<<slot;
        // Hardware stops at eight: never inspect a ninth record or its links.
        if(slot+1<lights.size())node=memory.Read(node+L::next);
    }
    return out;
}
} // namespace xdk
