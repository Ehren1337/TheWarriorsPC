// Native transport admission at a recognized producer's existing reservation.
// No opcode decoding, locking, allocation, state publication or payload copying.
#pragma once
#include "inline_constant_update.h"
#include "source_address_span.h"
#include "runtime/uniform_record.h"
namespace temp_recomp {
// Canonical must be stable and unit-stride within each64MiB region,as required
// by Normalize64MiBAddressSpan. A wholly contained span needs one mapping.
// Crossing spans retain all general endpoint and intermediate-boundary checks.
template<class Canonical>
inline std::optional<uint32_t> UniformAddressSpan(uint32_t address,uint32_t bytes,Canonical canonical){
    if(!InlineSpan(address,bytes))return {};
    const uint32_t first=canonical(address);
    if(uint64_t(first)+bytes>UINT32_MAX)return {};
    if(bytes<=0x4000000u&&(address&0x3ffffffu)<=0x4000000u-bytes)return first;
    return Normalize64MiBAddressSpan(address,bytes,canonical);
}
template<class Canonical>
inline bool NativeUniformHeaderEligible(uint32_t first,uint32_t words,uint32_t vectors,
    uint32_t source,uint32_t header,uint32_t stack,bool backward,Canonical canonical) {
    if(backward || words>UINT32_MAX/4 || (words&3) || !temp_uniform_record_bytes(first,words,vectors) ||
       !InlineSpan(source,words*4) || !InlineSpan(header,12) || !InlineSpan(stack,24))return false;
    // Only the changed header bytes need new alias guards. Existing payload REP
    // behavior, including forward overlap, is preserved by the original body.
    auto a=UniformAddressSpan(header,12,canonical);
    auto b=UniformAddressSpan(source,words*4,canonical);
    auto c=UniformAddressSpan(stack,24,canonical);
    return a&&b&&c&&!InlineOverlap(*a,12,*b,words*4)&&!InlineOverlap(*a,12,*c,24);
}
} // namespace temp_recomp
