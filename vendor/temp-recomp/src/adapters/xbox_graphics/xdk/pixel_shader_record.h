// XDK 5849 CPU compatibility records. Native GPU programs own separate snapshots.
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
namespace xdk {
constexpr uint32_t kPixelShaderRecordBytes5849=252;
inline void RequirePixelShaderLayout5849(uint32_t version,uint32_t device_bytes,uint32_t handle_offset,uint32_t flags_offset,uint32_t definition_offset){
    if(version!=5849||device_bytes<16||(handle_offset&3)||handle_offset>device_bytes-16||
       (flags_offset&3)||flags_offset>device_bytes-4||definition_offset!=8)
        throw std::invalid_argument("Unsupported native pixel-shader record layout");
}
struct PixelShaderSelectionShadow {uint32_t handle,final_inputs,constant_flags,texture_modes,dirty;bool definition_written;};
inline PixelShaderSelectionShadow PlanPixelShaderSelection5849(uint32_t handle,uint32_t previous_final,uint32_t previous_flags,uint32_t previous_modes,uint32_t dirty,std::span<const uint32_t>definition){
    if(!handle)return{0,previous_final,previous_flags,previous_modes,dirty|0x4800u|(previous_final?0x2000u:0u),false};
    if(definition.size()!=60)throw std::invalid_argument("Invalid native pixel-shader definition size");
    const uint32_t final=definition[8]|definition[9];
    return{handle,final,definition[59]&0x100u,definition[54],dirty|0x4000u|(!final&&previous_final?0x2000u:0u),true};
}
} // namespace xdk
