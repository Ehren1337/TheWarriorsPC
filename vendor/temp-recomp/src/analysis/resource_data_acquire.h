// Recognition only. No title addresses, original instruction bytes or runtime override.
#pragma once
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
namespace temp_recomp {
struct ResourceDataAcquire {
    static constexpr uint32_t code_bytes=75,wait_bytes=54;
    uint32_t entry,device_pointer,make_space,wait,block_on_time;
    uint32_t make_space_return,wait_return;
};
namespace resource_acquire_detail {
inline uint32_t Word(std::span<const uint8_t> c,uint32_t at) {
    return uint32_t(c[at])|uint32_t(c[at+1])<<8|uint32_t(c[at+2])<<16|uint32_t(c[at+3])<<24;
}
inline bool Shape(std::span<const uint8_t> c,uint32_t a,uint32_t b,uint32_t d,uint64_t expected) {
    uint64_t h=14695981039346656037ull;
    for(uint32_t i=0;i<c.size();++i) {
        const bool reloc=(i>=a&&i<a+4)||(i>=b&&i<b+4)||(i>=d&&i<d+4);
        h=(h^(reloc?0:c[i]))*1099511628211ull;
    }
    return h==expected;
}
} // namespace resource_acquire_detail
// Match BOTH complete bodies and every relocated dependency. The companion has
// two conditional waits; recognition never licenses dropping either wait.
inline std::optional<ResourceDataAcquire> RecognizeResourceDataAcquire(
    std::span<const uint8_t> code,uint32_t entry,std::span<const uint8_t> wait_code,
    uint32_t wait_entry,uint32_t device_pointer,uint32_t make_space,uint32_t block_on_time) {
    using namespace resource_acquire_detail;
    if(code.size()!=ResourceDataAcquire::code_bytes || wait_code.size()!=ResourceDataAcquire::wait_bytes ||
       !entry || !wait_entry || !device_pointer || !make_space || !block_on_time ||
       entry>std::numeric_limits<uint32_t>::max()-ResourceDataAcquire::code_bytes ||
       wait_entry>std::numeric_limits<uint32_t>::max()-ResourceDataAcquire::wait_bytes) return {};
    if(!Shape(code,13,25,58,0xbe3d9b9e322499daull) ||
       !Shape(wait_code,2,32,47,0x3a596a3ae5dff71eull))return {};
    if(Word(code,13)!=device_pointer || Word(wait_code,2)!=device_pointer ||
       entry+29+Word(code,25)!=make_space || entry+62+Word(code,58)!=wait_entry ||
       wait_entry+36+Word(wait_code,32)!=block_on_time ||
       wait_entry+51+Word(wait_code,47)!=block_on_time)return {};
    return ResourceDataAcquire{entry,device_pointer,make_space,wait_entry,block_on_time,entry+29,entry+62};
}
} // namespace temp_recomp
