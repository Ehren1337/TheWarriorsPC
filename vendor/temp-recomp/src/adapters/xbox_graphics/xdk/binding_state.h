// Source-library CPU binding bookkeeping, separate from native rendering.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
enum class BindingKind5849{Stream,Texture,Palette};
struct BindingMetadata5849{uint32_t destroy=0,texture_cache=0;bool destroy_edi=false;};
inline void RequireBindingLayout5849(uint32_t version,uint32_t size,uint32_t time,uint32_t textures,uint32_t palettes,uint32_t stream_size,uint32_t stride,uint32_t buffer){
 if(version!=5849||size<0xfa8||time!=0x2c||textures!=0xf88||palettes!=0xf98||stream_size!=12||stride!=0||buffer!=8)throw std::invalid_argument("Unsupported native binding CPU layout");
}
// LTCG can keep the resource in EDI instead of pushing it for destruction.
// Accept only the two verified release sequences; the scanner has already
// identified the complete API body. Length selection never reads past a prefix.
inline bool BindingDestroyUsesEdi5849(BindingKind5849 kind,std::span<const uint8_t>code){
 const unsigned call=kind==BindingKind5849::Stream?0x4a:kind==BindingKind5849::Texture?0x3c:kind==BindingKind5849::Palette?0x38:0;
 constexpr uint8_t release[]={0x8b,0xc1,0xa9,0xff,0xff,0x78,0,0x89,0x0f,0x75,5};
 return call&&code.size()>=call+5&&code[call]==0xe8&&!std::memcmp(code.data()+call-sizeof(release),release,sizeof(release));
}
inline uint32_t BindingRoutineBytes5849(BindingKind5849 kind,std::span<const uint8_t>code){
 switch(kind){
  case BindingKind5849::Stream:return 0x81;
  case BindingKind5849::Texture:return BindingDestroyUsesEdi5849(kind,code)?0x89:0x84;
  case BindingKind5849::Palette:return 0x3f;
 }
 throw std::invalid_argument("Invalid native binding kind");
}
inline BindingMetadata5849 ReadBindingMetadata5849(BindingKind5849 kind,std::span<const uint8_t>code,uint32_t entry,uint32_t device_bytes){
 const uint32_t minimum=BindingRoutineBytes5849(kind,code);
 if(code.size()<minimum)throw std::invalid_argument("Unsupported native binding release metadata");
 const bool edi=BindingDestroyUsesEdi5849(kind,code);
 const unsigned call=kind==BindingKind5849::Stream?(edi?0x4a:0x4b):kind==BindingKind5849::Texture?(edi?0x3c:0x3e):(edi?0x38:0x3a);
 if(!edi){
  if(code[call-1]!=0x50||code[call]!=0xe8)throw std::invalid_argument("Unsupported native binding release metadata");
  constexpr uint8_t mask[]={0xf7,0xc1,0xff,0xff,0x78,0};if(std::memcmp(code.data()+call-11,mask,6))throw std::invalid_argument("Unsupported native binding reference mask");
 }
 int32_t displacement;std::memcpy(&displacement,code.data()+call+1,4);const int64_t target=int64_t(entry)+call+5+displacement;
 if(entry<0x10000||uint64_t(entry)+minimum>UINT32_MAX||target<0x10000||target>UINT32_MAX)throw std::invalid_argument("Invalid native binding destroy target");
 BindingMetadata5849 result{uint32_t(target),0,edi};
 if(kind==BindingKind5849::Stream){const uint8_t same[]={0x83,0xc9,0x40},changed[]={0x83,0xc9,0x70};if(std::memcmp(code.data()+0x70,same,3)||std::memcmp(code.data()+0x7e,changed,3))throw std::invalid_argument("Unsupported native stream dirty flags");}
 if(kind==BindingKind5849::Texture){const unsigned cache=edi?0x81:0x79;if(code[cache]!=0xc7||code[cache+1]!=0x44||code[cache+2]!=(edi?0x9d:0xb5))throw std::invalid_argument("Unsupported native texture cache metadata");uint32_t reset;result.texture_cache=code[cache+3];std::memcpy(&reset,code.data()+cache+4,4);if(result.texture_cache!=0xc||reset!=0x80000000||device_bytes<16||result.texture_cache>device_bytes-16)throw std::invalid_argument("Invalid native texture cache field");}
 return result;
}
inline uint32_t StreamBindingDirty5849(uint32_t dirty,uint32_t before,uint32_t after){return dirty|(before==after?0x40u:0x70u);}
struct TextureBindingShadow5849{uint32_t cache,dirty;bool written;};
inline TextureBindingShadow5849 PlanTextureBinding5849(uint32_t cache,uint32_t dirty,bool had_texture,bool texture,uint32_t format){
 if(!texture)return {0x80000000,dirty|0x4800,true};
 uint32_t next=format&0x20f4;if(cache==next)return {cache,dirty,false};
 if(next&0x2000){next&=~0x2000u;const auto colour=format&0xff00;if(colour>=0x2a00&&colour<=0x3100)next|=0x40000000;}
 return {next,dirty|0x4000u|(had_texture?0:0x800u),true};
}
} // namespace xdk
