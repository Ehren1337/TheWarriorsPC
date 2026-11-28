// Exact relocated library-shape recognition; no title addresses or stored game bytes.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
namespace temp_recomp {
struct CrtCaseCompare {
    static constexpr uint32_t wrapper_bytes=67,ascii_bytes=78;
    uint32_t entry,locale,ascii,locale_helper;
};
namespace crt_case_detail {
inline uint32_t Word(std::span<const uint8_t> b,uint32_t at) {
    return uint32_t(b[at])|uint32_t(b[at+1])<<8|uint32_t(b[at+2])<<16|uint32_t(b[at+3])<<24;
}
inline uint64_t Fingerprint(std::span<const uint8_t> b,bool relocated) {
    uint64_t h=14695981039346656037ull;
    for(uint32_t i=0;i<b.size();++i) {
        const bool operand=relocated&&((i>=2&&i<6)||(i>=10&&i<14)||(i>=30&&i<34)||(i>=42&&i<46));
        h=(h^(operand?0:b[i]))*1099511628211ull;
    }
    return h;
}
}
inline std::optional<CrtCaseCompare> RecognizeCrtCaseCompare(std::span<const uint8_t> wrapper,
    uint32_t entry,std::span<const uint8_t> ascii,uint32_t ascii_entry) {
    using namespace crt_case_detail;
    if(wrapper.size()!=CrtCaseCompare::wrapper_bytes||ascii.size()!=CrtCaseCompare::ascii_bytes||
       !entry||!ascii_entry||uint64_t(entry)+wrapper.size()>0x100000000ull||
       uint64_t(ascii_entry)+ascii.size()>0x100000000ull)return {};
    if(Fingerprint(wrapper,true)!=0xfe93f85312f973e1ull||
       Fingerprint(ascii,false)!=0x093dd787c72a05f8ull)return {};
    const uint32_t locale=Word(wrapper,2),helper=entry+34+Word(wrapper,30);
    if(!locale||locale>0xfffffffc||!helper||entry+14+Word(wrapper,10)!=ascii_entry||
       entry+46+Word(wrapper,42)!=helper)return {};
    return CrtCaseCompare{entry,locale,ascii_entry,helper};
}
}
