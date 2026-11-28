// Candidate admission for compiler-proven stack uploads. No writes or ownership
// changes. Caller retains the recognized original reservation and copy order.
#pragma once
#include "inline_constant_update.h"
#include "source_address_span.h"
#include "runtime/uniform_record.h"
namespace temp_recomp {
// As with Normalize64MiBAddressSpan,the supplied address model must be unit
// stride within each 64MiB region. A contained span therefore needs one mapping;
// crossing spans still receive every boundary check from the general helper.
template<uint32_t Bytes,class Canonical>
inline std::optional<uint32_t> StackUniformSpan(uint32_t address,Canonical canonical) {
    static_assert(Bytes && Bytes<0x4000000);
    if(!InlineSpan(address,Bytes))return {};
    const uint32_t first=canonical(address);
    if(uint64_t(first)+Bytes>UINT32_MAX)return {};
    if((address&0x3ffffffu)<=0x4000000u-Bytes)return first;
    return Normalize64MiBAddressSpan(address,Bytes,canonical);
}
template<uint32_t First,uint32_t Words,uint32_t SourceDelta,class Canonical>
inline bool StackUniformHeaderEligible(uint32_t vectors,uint32_t stack,
    uint32_t header,bool backward,Canonical canonical) {
    static_assert(Words && !(Words&3) && Words<=124);
    static_assert(SourceDelta>=12 && SourceDelta+uint64_t(Words)*4<=65536);
    constexpr uint32_t bytes=12+Words*4;
    constexpr uint32_t stack_bytes=12+SourceDelta+Words*4;
    if(backward || !temp_uniform_record_bytes(First,Words,vectors) ||
       !InlineSpan(stack,stack_bytes) || !InlineSpan(header,bytes))return false;
    // The union includes saved registers,return/argument slots and source.
    // Requiring it disjoint from the entire output also admits fixed memcpy.
    auto input=StackUniformSpan<stack_bytes>(stack,canonical);
    auto output=StackUniformSpan<bytes>(header,canonical);
    return input&&output&&!InlineOverlap(*input,stack_bytes,*output,bytes);
}
} // namespace temp_recomp
