// All-path caller/helper/upload effects;not runtime ownership or binding.
#pragma once
#include "bounded_preparation_effects.h"
#include <set>
namespace temp_recomp {
struct BranchedPreparationPath {BoundedPreparationEffects effects;std::vector<bool>decisions;};
struct BranchedPreparationEffects {uint32_t begin,end;std::vector<BranchedPreparationPath>paths;};
inline std::set<uint32_t>PreparationHelperEntries(const BranchedPreparationEffects&region){
    std::set<uint32_t>entries;
    for(const auto&path:region.paths){auto path_entries=PreparationHelperEntries(path.effects);entries.insert(path_entries.begin(),path_entries.end());}
    return entries;
}
inline std::optional<BranchedPreparationEffects>AnalyzeBranchedPreparationEffects(
    std::span<const uint8_t>code,uint32_t base,uint32_t writer,std::span<const PreparationLeaf>leaves,PreparationSpecialization specialize={}){
    if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX)return {};
    ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
    std::set<uint32_t>boundaries{uint32_t(code.size())};std::vector<uint32_t>targets;
    for(uint32_t at=0;at<code.size();){
        ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+at,code.size()-at,&in,op))||!in.length)return {};
        boundaries.insert(at);const uint32_t next=at+in.length;
        if(in.meta.category==ZYDIS_CATEGORY_COND_BR||in.meta.category==ZYDIS_CATEGORY_UNCOND_BR){
            if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||!op[0].imm.is_relative)return {};
            const int64_t target=int64_t(next)+op[0].imm.value.s;if(target<0||uint64_t(target)>code.size())return {};targets.push_back(uint32_t(target));
        }at=next;
    }
    for(auto target:targets)if(!boundaries.count(target))return {};
    BranchedPreparationEffects result{base,base+uint32_t(code.size()),{}};std::vector<std::vector<bool>>pending(1);
    size_t attempts=0,instructions=0,accesses=0;bool uploads=false;
    while(!pending.empty()){
        if(++attempts>255)return {};leaf_effect_detail::BranchTrace trace;trace.preparation_region=true;trace.choices=std::move(pending.back());pending.pop_back();
        auto proof=preparation_effect_detail::Composer(base,writer,leaves,specialize).Run(code,&trace,true);
        if(trace.needs_choice){
            if(trace.choices.size()>=7)return {};auto other=trace.choices;other.push_back(true);trace.choices.push_back(false);pending.push_back(std::move(other));pending.push_back(std::move(trace.choices));continue;
        }
        if(!proof)return {};
        if(trace.used!=trace.choices.size()||proof->memory.output_registers[4]!=LeafValue{4,0}||proof->memory.uses_x87_arithmetic||result.paths.size()>=128)return {};
        instructions+=proof->memory.instruction_offsets.size();accesses+=proof->memory.accesses.size();if(instructions>32768||accesses>32768)return {};
        uploads|=!proof->uploads.empty();result.paths.push_back({std::move(*proof),std::move(trace.choices)});
    }
    return uploads?std::optional(std::move(result)):std::nullopt;
}
} // namespace temp_recomp
