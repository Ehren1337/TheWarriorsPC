// Native CPU gamma bookkeeping;XDK layout metadata is supplied by caller.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
constexpr uint32_t kGammaRampBytes=768;
struct GammaLayout5849 {uint32_t version,device_bytes,ramps,pending,current,swaps;};
inline void RequireGammaLayout5849(const GammaLayout5849&l){
 if(l.version!=5849||!l.device_bytes||l.pending!=l.ramps+2*kGammaRampBytes||l.current!=l.pending+8||l.swaps!=l.current+0x6c)throw std::invalid_argument("Unsupported native gamma layout");
 const std::array<std::array<uint32_t,2>,4>ranges{{{l.ramps,2*kGammaRampBytes},{l.pending,8},{l.current,4},{l.swaps,4}}};
 for(unsigned i=0;i<ranges.size();++i){const auto a=ranges[i];if((a[0]&3)||uint64_t(a[0])+a[1]>l.device_bytes)throw std::invalid_argument("Invalid native gamma field bounds");for(unsigned j=0;j<i;++j){const auto b=ranges[j];if(uint64_t(a[0])<uint64_t(b[0])+b[1]&&uint64_t(b[0])<uint64_t(a[0])+a[1])throw std::invalid_argument("Overlapping native gamma fields");}}
}
struct GammaUpdate5849 {bool changed=false,immediate=false;uint32_t slot=0;};
inline GammaUpdate5849 StoreGamma5849(std::span<uint8_t>device,const GammaLayout5849&l,std::span<const uint8_t>input,uint32_t flags){
 RequireGammaLayout5849(l);if(device.size()<l.device_bytes||input.size()<kGammaRampBytes)throw std::invalid_argument("Missing native gamma backing");
 auto read=[&](uint32_t p){uint32_t value;std::memcpy(&value,device.data()+p,4);return value;};
 const uint32_t previous=read(l.current);if(previous>1)throw std::invalid_argument("Invalid native gamma current slot");
 if(!std::memcmp(device.data()+l.ramps+previous*kGammaRampBytes,input.data(),kGammaRampBytes))return {};
 const uint32_t slot=read(l.swaps)&1;auto*destination=device.data()+l.ramps+slot*kGammaRampBytes;
 // Match original forward dword copying,including overlapping/unaligned source.
 for(unsigned n=0;n<kGammaRampBytes;n+=4){uint32_t value;std::memcpy(&value,input.data()+n,4);std::memcpy(destination+n,&value,4);}
 std::memcpy(device.data()+l.current,&slot,4);const bool immediate=(flags&2)!=0;
 if(!immediate){const uint32_t pending=1;std::memcpy(device.data()+l.pending+slot*4,&pending,4);}
 return {true,immediate,slot};
}
} // namespace xdk
