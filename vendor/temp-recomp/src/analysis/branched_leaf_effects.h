// Conservative all-path analysis for small forward-only x86 leaf helpers.
// Original instructions/math remain intact. This proves effects, not ownership,
// runtime binding, instruction equivalence, or safe aliasing between roots.
#pragma once
#include "bounded_leaf_effects.h"
#include <algorithm>
#include <set>
namespace temp_recomp {
struct BranchedLeafEffects {
    std::vector<BoundedLeafEffects> paths;
    uint32_t code_bytes=0,x87_peak_depth=0;
};
inline std::optional<BranchedLeafEffects> AnalyzeBranchedLeafEffects(std::span<const uint8_t>code) {
    if(code.empty()||code.size()>4096)return {};
    ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
    std::set<uint32_t>boundaries;std::vector<uint32_t>targets;
    // Decode the entire caller-provided body first. A branch into another
    // instruction's bytes must never become a separately accepted path.
    uint32_t at=0;
    while(at<code.size()){
        ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+at,code.size()-at,&in,op))||!in.length)return {};
        boundaries.insert(at);const uint32_t next=at+in.length;
        if(in.meta.category==ZYDIS_CATEGORY_COND_BR||in.meta.category==ZYDIS_CATEGORY_UNCOND_BR){
            if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||!op[0].imm.is_relative)return {};
            const int64_t target=int64_t(next)+op[0].imm.value.s;
            if(target<int64_t(next)||uint64_t(target)>=code.size())return {};
            targets.push_back(uint32_t(target));
        }
        at=next;
    }
    for(auto target:targets)if(!boundaries.count(target))return {};
    BranchedLeafEffects result;result.code_bytes=uint32_t(code.size());
    std::vector<std::vector<bool>>pending(1);
    size_t attempts=0,total_instructions=0,total_accesses=0;
    while(!pending.empty()){
        if(++attempts>255)return {};
        leaf_effect_detail::BranchTrace trace;trace.choices=std::move(pending.back());pending.pop_back();
        auto proof=leaf_effect_detail::Machine{}.Run(code,0,{},false,false,&trace);
        if(trace.needs_choice){
            if(trace.choices.size()>=7)return {};
            auto other=trace.choices;other.push_back(true);trace.choices.push_back(false);
            pending.push_back(std::move(other));pending.push_back(std::move(trace.choices));continue;
        }
        if(!proof||trace.used!=trace.choices.size()||result.paths.size()>=128)return {};
        // The supported helper ABI preserves all nonvolatile GPR roots. ESP
        // additionally includes the original RET's exact stack adjustment.
        for(unsigned r:{3u,5u,6u,7u})if(proof->output_registers[r]!=LeafValue{int(r),0})return {};
        if(!result.paths.empty()&&proof->return_pop_bytes!=result.paths.front().return_pop_bytes)return {};
        total_instructions+=proof->instruction_offsets.size();total_accesses+=proof->accesses.size();
        if(total_instructions>32768||total_accesses>32768)return {};
        result.x87_peak_depth=std::max(result.x87_peak_depth,proof->x87_peak_depth);
        result.paths.push_back(std::move(*proof));
    }
    return result.paths.empty()?std::nullopt:std::optional(std::move(result));
}
} // namespace temp_recomp
