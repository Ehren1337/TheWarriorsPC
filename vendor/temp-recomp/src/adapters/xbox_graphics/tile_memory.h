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
// Carried forward from runtime/xdk/tile_memory.h and runtime/xdk/d3d8.cpp.
#pragma once
#include "../../render/native_memory_region.h"
#include <array>
#include <cstdint>
#include <stdexcept>
namespace xdk {
struct TileMemoryLayout5849 {uint32_t version,device_bytes,table,controller,count,stride;};
inline void RequireTileMemoryLayout5849(const TileMemoryLayout5849&l){
 // 4928 keeps the 5849 tile records but 8 bytes less after the depth bounds (SetTile: 0x2260 and 0x23C0).
 const bool v4928=l.device_bytes==0x2c30&&l.table==0x2260&&l.controller==0x23c0;
 // 5344 has the 5455 records with 4 bytes less between them (SetTile: 0x1694 and 0x17F8).
 const bool v5344=l.device_bytes==0x2070&&l.table==0x1694&&l.controller==0x17f8;
 if(l.version!=5849||l.count!=8||l.stride!=24||(l.controller!=l.table+0x168&&!v4928&&!v5344)||
    uint64_t(l.table)+uint64_t(l.count)*l.stride>l.device_bytes||uint64_t(l.controller)+4>l.device_bytes)
  throw std::invalid_argument("Unsupported native tile-memory CPU layout");
}
inline void RequireTileMemoryLayout(const TileMemoryLayout5849&l){
 if(l.version==5849){RequireTileMemoryLayout5849(l);return;}
 const bool v3925=l.version==3925&&l.device_bytes==0x2b90&&l.table==0x21bc&&l.controller==0x2308;
 const bool v4134=l.version==4134&&l.device_bytes==0x2ae0&&l.table==0x211c&&l.controller==0x2268;
 if((!v3925&&!v4134)||l.count!=8||l.stride!=24)
  throw std::invalid_argument("Unsupported native tile-memory CPU layout");
}
using TileRecord5849=std::array<uint32_t,6>;
inline TileRecord5849 CanonicalTileRecord5849(TileRecord5849 r){
 if(!r[1])return {};
 if(!(r[0]&0x80000000u)){r[4]=0;r[5]=0;}
 return r;
}
inline gpu::MemoryRegion NativePhysicalTileRegion5849(uint32_t physical,uint32_t bytes,uint32_t pitch,uint32_t physical_bytes){
 if(!bytes||!pitch||pitch>bytes||uint64_t(physical)+bytes>physical_bytes)
  throw std::invalid_argument("Invalid native tile-memory allocation");
 return {physical,bytes,pitch};
}
inline gpu::MemoryRegion NativeTileRegion5849(const TileRecord5849&r,uint32_t physical_bytes){
 if(!r[1])return {};
 return NativePhysicalTileRegion5849(r[1]&0x0fffffffu,r[2],r[3],physical_bytes);
}
inline gpu::MemoryRegion NativeTileRegion(const TileMemoryLayout5849&l,const TileRecord5849&r,uint32_t physical_bytes){
 RequireTileMemoryLayout(l);
 if(l.version==5849)return NativeTileRegion5849(r,physical_bytes);
 if(!r[1])return {};
 return NativePhysicalTileRegion5849(r[1]&0x03ffffffu,r[2],r[3],physical_bytes);
}

template<class Host>
void PublishTileMemory(uint32_t slot, gpu::MemoryRegion region, Host& host) {
    host.RequireOwnership();
    if (region.bytes) region.identity = host.VirtualAddress(region.identity);
    gpu::MemoryRegionBindings::Validate(slot, region);
    host.Drain();
    host.UpdateOwner(slot, region);
}

// The modern CPU wrapper writes an enabled record before handing over
// ownership. A disabled record is cleared only after the handover completes.
template<class Host>
void SetTileMemory(const TileMemoryLayout5849& layout, uint32_t device, uint32_t slot,
                   uint32_t pointer, uint32_t physical_bytes, Host& host) {
    RequireTileMemoryLayout(layout);
    if (slot >= layout.count) throw std::invalid_argument("Invalid native tile slot");
    TileRecord5849 record{};
    gpu::MemoryRegion region;
    {
        auto backing = host.AcquireBacking();
        if (!backing.Contains(device + layout.table, layout.count * layout.stride) ||
            (pointer && !backing.Contains(pointer, sizeof(record))))
            throw std::invalid_argument("Unmapped native tile descriptor");
        if (pointer) record = host.ReadRecord(pointer);
        record = CanonicalTileRecord5849(record);
        region = NativeTileRegion(layout, record, physical_bytes);
        if (region.bytes && !backing.Contains(host.VirtualAddress(region.identity), region.bytes))
            throw std::invalid_argument("Unmapped native tile allocation");
    }
    host.RequireOwnership();
    const uint32_t destination = device + layout.table + slot * layout.stride;
    if (region.bytes) host.WriteRecord(destination, record);
    PublishTileMemory(slot, region, host);
    if (!region.bytes) host.WriteRecord(destination, record);
}

template<class Host>
void DisableTileMemory(const TileMemoryLayout5849& layout, uint32_t device, uint32_t controller,
                       uint32_t slot, Host& host) {
    RequireTileMemoryLayout(layout);
    if (controller != device + layout.controller || slot >= layout.count)
        throw std::invalid_argument("Unknown native tile controller/slot");
    PublishTileMemory(slot, {}, host);
}

template<class Host>
void EnableTileMemory(const TileMemoryLayout5849& layout, uint32_t device, uint32_t controller,
                      uint32_t slot, uint32_t physical, uint32_t bytes, uint32_t pitch, uint32_t physical_bytes,
                      Host& host) {
    RequireTileMemoryLayout(layout);
    if (controller != device + layout.controller || slot >= layout.count || physical >= physical_bytes)
        throw std::invalid_argument("Unknown native tile controller/slot/allocation");
    // Direct driver calls can own physical base zero.
    const auto region = NativePhysicalTileRegion5849(physical, bytes, pitch, physical_bytes);
    {
        auto backing = host.AcquireBacking();
        if (!backing.Contains(host.VirtualAddress(region.identity), region.bytes))
            throw std::invalid_argument("Unmapped native tile allocation");
    }
    PublishTileMemory(slot, region, host);
}


} // namespace xdk
