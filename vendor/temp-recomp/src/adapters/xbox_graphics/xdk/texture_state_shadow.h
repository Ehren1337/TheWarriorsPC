// Native texture API CPU shadows. No command encoding reaches the renderer.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
inline void RequireTextureStateLayout5849(uint32_t version,uint32_t stage_words,uint32_t device_size){if(version!=5849||stage_words!=32||device_size<0x954)throw std::invalid_argument("Unsupported native texture-state CPU layout");}
struct TextureCoordinateMetadata5849{uint32_t mask_offset,selection;};
inline uint32_t TextureCoordinateRoutineBytes5849(std::span<const uint8_t> code){
 // Reviewed register-input layout: selection byte, one persistent mask read,
 // retained register mask update and the same dirty bits; one stack input.
 if(code.size()>=0x104&&code[0xa5]==0x88&&code[0xa6]==0x8e&&
    code[0xc4]==0x8b&&code[0xc5]==0x83&&code[0xe5]==0x23&&code[0xe6]==0xe8&&
    code[0xe7]==0xa1&&code[0xee]==0x89&&code[0xef]==0xab&&code[0xf4]==0x0d&&
    code[0xfa]==0xa3&&code[0x101]==0xc2&&code[0x102]==4&&code[0x103]==0)
  return 0x104;

 for(uint32_t shift:{0u,10u}){
  if(code.size()<0xfbu+shift)continue;
  if(code[0x9e+shift]==0x88&&code[0x9f+shift]==0x9f&&code[0xbd+shift]==0x8b&&code[0xbe+shift]==0x86&&
     code[0xd5+shift]==0x8b&&code[0xd6+shift]==0x9e&&code[0xea+shift]==0x89&&code[0xeb+shift]==0x86&&code[0xf6+shift]==0x0d)
   return 0x105+shift;
 }
 throw std::invalid_argument("Unsupported native texture-coordinate metadata");
}
inline TextureCoordinateMetadata5849 ReadTextureCoordinateMetadata5849(std::span<const uint8_t>code,uint32_t device_size){
 const uint32_t bytes=TextureCoordinateRoutineBytes5849(code);
 if(bytes==0x104){
  TextureCoordinateMetadata5849 result;uint32_t write,dirty,dirty_read,dirty_write;
  std::memcpy(&result.selection,code.data()+0xa7,4);std::memcpy(&result.mask_offset,code.data()+0xc6,4);
  std::memcpy(&write,code.data()+0xf0,4);std::memcpy(&dirty,code.data()+0xf5,4);
  std::memcpy(&dirty_read,code.data()+0xe8,4);std::memcpy(&dirty_write,code.data()+0xfb,4);
  if(result.selection<0x10000||result.selection>UINT32_MAX-3||result.mask_offset!=0x950||
     write!=result.mask_offset||device_size<4||result.mask_offset>device_size-4||
     dirty!=0x47f||dirty_read<0x10000||dirty_read!=dirty_write)
   throw std::invalid_argument("Invalid native texture-coordinate CPU fields");
  return result;
 }
 const uint32_t shift=bytes-0x105;
 if(code.size()<bytes||code[bytes-3]!=0xc2||code[bytes-2]!=8||code[bytes-1]!=0)
  throw std::invalid_argument("Unsupported native texture-coordinate metadata");
 TextureCoordinateMetadata5849 result;uint32_t read2,write,dirty;
 std::memcpy(&result.selection,code.data()+0xa0+shift,4);std::memcpy(&result.mask_offset,code.data()+0xbf+shift,4);
 std::memcpy(&read2,code.data()+0xd7+shift,4);std::memcpy(&write,code.data()+0xec+shift,4);std::memcpy(&dirty,code.data()+0xf7+shift,4);
 if(result.selection<0x10000||result.selection>UINT32_MAX-3||result.mask_offset!=0x950||read2!=result.mask_offset||write!=result.mask_offset||device_size<4||result.mask_offset>device_size-4||dirty!=0x47f)throw std::invalid_argument("Invalid native texture-coordinate CPU fields");return result;
}
struct TextureCoordinateShadow5849{uint32_t mask,dirty;uint8_t selection;};
inline TextureCoordinateShadow5849 PlanTextureCoordinate5849(uint32_t stage,uint32_t value,uint32_t mask,uint32_t dirty){
 if(stage>=4)throw std::invalid_argument("Invalid native texture stage");const auto mode=value&0xffff0000u;const bool generated=mode==0x10000||mode==0x30000;const uint32_t bit=1u<<stage;
 return {(mask&~bit)|(generated?bit:0),dirty|0x47fu|(!mask&&generated?0x200u:0u),uint8_t((mode?stage:value)+9)};
}
inline uint32_t TextureStateDirty5849(uint32_t stage,uint32_t type,uint32_t value){
 if(stage>=4||type>=32)throw std::invalid_argument("Invalid native texture state");if(type<12)return 1u<<stage;if(type==12)return value<25?0x800:0x480f;if(type<21)return 0x800;if(type==21)return 0x400;return 0;
}
} // namespace xdk
