// Admission for a recognized x86 inline writer. No GPU opcodes, game addresses,
// allocations or output writes. The caller owns serialization and source memory.
#pragma once
#include <cstdint>
#include <optional>
namespace temp_recomp {
// Recognized writer takes its small branch only when words + 3 < 128.
// Whole vectors therefore end at 124; larger updates keep original reservation.
inline constexpr uint32_t kInlineConstantSmallMaxWords = 124;
struct InlineConstantRequest {
    uint32_t first,words,source,stack,cursor,threshold,read_cursor,scratch,scratch_bytes;
    uint32_t device,device_bytes;
    bool backward;
};
struct InlineConstantPlan {uint32_t first,words,source,cursor,end,stack;};
// Facts for compiler-selected stack sources. Unknown arguments remain optional;
// the caller must hold its device lock before reading these actual arguments.
struct InlineConstantStackSource {
    uint32_t return_pc,delta;std::optional<uint32_t> first,words;
};
inline bool MatchesInlineConstantStackSource(const InlineConstantStackSource&fact,
    uint32_t stack,uint32_t return_pc,uint32_t first,uint32_t words,uint32_t source) {
    return return_pc==fact.return_pc && fact.delta>=12 && words &&
        words<=kInlineConstantSmallMaxWords && !(words&3) &&
        uint64_t(fact.delta)+uint64_t(words)*4<=65536 &&
        uint64_t(stack)+fact.delta+uint64_t(words)*4<=UINT32_MAX &&
        source==stack+fact.delta && (!fact.first || first==*fact.first) &&
        (!fact.words || words==*fact.words);
}

inline bool InlineSpan(uint32_t address,uint32_t bytes) {
    return bytes && address>=0x10000 && uint64_t(address)+bytes<=UINT32_MAX;
}
inline bool InlineOverlap(uint32_t a,uint32_t n,uint32_t b,uint32_t m) {
    return uint64_t(a)+n>b && uint64_t(b)+m>a;
}
template<class CanonicalAddress>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
std::optional<InlineConstantPlan> PlanInlineConstantUpdate(
    const InlineConstantRequest& r,uint32_t vectors,CanonicalAddress canonical) {
    if(r.backward || !r.words || r.words>kInlineConstantSmallMaxWords || (r.words&3) ||
       r.first>=vectors || r.words/4>vectors-r.first || r.stack<0x1000c ||
       !InlineSpan(r.stack-12,24) || !InlineSpan(r.source,r.words*4) ||
       !InlineSpan(r.scratch,r.scratch_bytes) || !InlineSpan(r.device,r.device_bytes) ||
       (r.cursor&3) || r.read_cursor<r.scratch || r.read_cursor>r.cursor ||
       r.cursor<r.scratch || r.cursor>=r.threshold ||
       r.threshold>uint64_t(r.scratch)+r.scratch_bytes ||
       uint64_t(r.cursor)+12+r.words*4>uint64_t(r.scratch)+r.scratch_bytes) return {};
    // The caller supplies a stable alias model while holding its device lock.
    // Normalize each span once, including its final byte, before pair checks.
    struct Span {uint32_t address,bytes;};
    auto normalize=[&](uint32_t address,uint32_t n)->std::optional<Span>{
        const uint32_t start=canonical(address);
        if(uint64_t(start)+n>UINT32_MAX || canonical(address+n-1)!=start+n-1)return {};
        return Span{start,n};
    };
    auto source=normalize(r.source,r.words*4),scratch=normalize(r.scratch,r.scratch_bytes);
    auto stack=normalize(r.stack-12,24),device=normalize(r.device,r.device_bytes);
    if(!source || !scratch || !stack || !device)return {};
    auto aliases=[](Span a,Span b){return InlineOverlap(a.address,a.bytes,b.address,b.bytes);};
    if(aliases(*source,*scratch) || aliases(*source,*stack) || aliases(*source,*device) ||
       aliases(*stack,*scratch) || aliases(*stack,*device) || aliases(*scratch,*device))return {};
    return InlineConstantPlan{r.first,r.words,r.source,r.cursor,r.cursor+12+r.words*4,r.stack};
}

// The recognized writer calls the host refill only after saving another return
// address. Reuse its existing arena only when that refill would do no work but
// rewind pointers: fully consumed, standard guard size, no allocation needed.
template<class CanonicalAddress>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
std::optional<InlineConstantPlan> PlanInlineConstantRewind(
    const InlineConstantRequest&r,uint32_t vectors,uint32_t refill_return_pc,
    CanonicalAddress canonical) {
    if(!InlineSpan(refill_return_pc,1) || r.backward || !r.words || r.words>kInlineConstantSmallMaxWords || (r.words&3) ||
       r.first>=vectors || r.words/4>vectors-r.first || r.stack<0x10010 ||
       !InlineSpan(r.stack-16,28) || !InlineSpan(r.source,r.words*4) ||
       !InlineSpan(r.scratch,r.scratch_bytes) || !InlineSpan(r.device,r.device_bytes) ||
       r.scratch_bytes<0x10000 || (r.scratch_bytes&0xfff) || (r.cursor&3) ||
       r.read_cursor!=r.cursor || r.cursor<r.threshold ||
       uint64_t(r.cursor)>uint64_t(r.scratch)+r.scratch_bytes ||
       uint64_t(r.threshold)!=uint64_t(r.scratch)+r.scratch_bytes-0x1000) return {};
    struct Span {uint32_t address,bytes;};
    auto normalize=[&](uint32_t address,uint32_t n)->std::optional<Span>{
        const uint32_t start=canonical(address);
        if(uint64_t(start)+n>UINT32_MAX || canonical(address+n-1)!=start+n-1)return {};
        return Span{start,n};
    };
    auto source=normalize(r.source,r.words*4),scratch=normalize(r.scratch,r.scratch_bytes);
    auto stack=normalize(r.stack-16,28),device=normalize(r.device,r.device_bytes);
    if(!source || !scratch || !stack || !device)return {};
    auto aliases=[](Span a,Span b){return InlineOverlap(a.address,a.bytes,b.address,b.bytes);};
    if(aliases(*source,*scratch) || aliases(*source,*stack) || aliases(*source,*device) ||
       aliases(*stack,*scratch) || aliases(*stack,*device) || aliases(*scratch,*device))return {};
    return InlineConstantPlan{r.first,r.words,r.source,r.scratch,r.scratch+12+r.words*4,r.stack};
}

// Same admission as PlanInlineConstantUpdate for the runtime's address model,
// which is unit-stride inside each 64MiB region. A stack-affine source in the
// same region reuses the stack mapping; crossing/wrapping cases use the general
// native planner. This never chooses a packet writer or publishes an effect.
template<class CanonicalAddress>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
std::optional<InlineConstantPlan> PlanStackSourceConstantUpdate(
    const InlineConstantRequest&r,uint32_t vectors,uint32_t delta,CanonicalAddress canonical) {
    const uint64_t bytes=uint64_t(delta)+uint64_t(r.words)*4+12;
    if(delta<12 || uint64_t(delta)+uint64_t(r.words)*4>65536 ||
       uint64_t(r.stack)+delta>UINT32_MAX || r.source!=r.stack+delta ||
       r.stack<12 || bytes>0x4000000 ||
       ((r.stack-12)&0x3ffffffu)>0x4000000-bytes)
        return PlanInlineConstantUpdate(r,vectors,canonical);
    if(r.backward || !r.words || r.words>kInlineConstantSmallMaxWords || (r.words&3) ||
       r.first>=vectors || r.words/4>vectors-r.first || r.stack<0x1000c ||
       !InlineSpan(r.stack-12,24) || !InlineSpan(r.source,r.words*4) ||
       !InlineSpan(r.scratch,r.scratch_bytes) || !InlineSpan(r.device,r.device_bytes) ||
       (r.cursor&3) || r.read_cursor<r.scratch || r.read_cursor>r.cursor ||
       r.cursor<r.scratch || r.cursor>=r.threshold ||
       r.threshold>uint64_t(r.scratch)+r.scratch_bytes ||
       uint64_t(r.cursor)+12+r.words*4>uint64_t(r.scratch)+r.scratch_bytes)return {};
    const uint32_t stack=canonical(r.stack-12);
    if(uint64_t(stack)+bytes>UINT32_MAX)return PlanInlineConstantUpdate(r,vectors,canonical);
    const uint32_t source=stack+12+delta;
    auto normalize=[&](uint32_t address,uint32_t n)->std::optional<uint32_t>{
        const uint32_t start=canonical(address);
        if(uint64_t(start)+n>UINT32_MAX || canonical(address+n-1)!=start+n-1)return {};
        return start;
    };
    auto scratch=normalize(r.scratch,r.scratch_bytes),device=normalize(r.device,r.device_bytes);
    if(!scratch||!device || InlineOverlap(source,r.words*4,*scratch,r.scratch_bytes) ||
       InlineOverlap(source,r.words*4,*device,r.device_bytes) ||
       InlineOverlap(stack,24,*scratch,r.scratch_bytes) ||
       InlineOverlap(stack,24,*device,r.device_bytes) ||
       InlineOverlap(*scratch,r.scratch_bytes,*device,r.device_bytes))return {};
    return InlineConstantPlan{r.first,r.words,r.source,r.cursor,r.cursor+12+r.words*4,r.stack};
}

} // namespace temp_recomp
