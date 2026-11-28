// Find larger regions only from automatically proved adjacent preparations.
#pragma once
#include "uniform_preparation_effects.h"
#include "branched_preparation_effects.h"
#include "bound_leaf_code_source.h"
namespace temp_recomp {
struct BranchedUniformPreparationEffects {uint32_t owner;BranchedPreparationEffects effects;};
inline std::vector<BranchedUniformPreparationEffects>FindBranchedUniformPreparationEffects(const Analysis&a){
    auto fixed=FindUniformPreparationEffects(a);if(fixed.size()<2)return {};
    const auto writer=a.cfg.symbols.find("TEMP_InlineVertexConstantWriter");if(writer==a.cfg.symbols.end())return {};
    auto helpers=FindUniformLeafEffects(a);std::vector<PreparationLeaf>leaves;for(const auto&h:helpers)leaves.push_back({h.entry,&h.effects});
    std::multimap<uint32_t,uint32_t>incoming;for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)incoming.emplace(in.target,at);
    for(const auto&[at,jt]:a.jump_tables)for(auto target:jt.targets)incoming.emplace(target,at);
    for(const auto&[at,h]:a.cfg.hooks)for(const auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)incoming.emplace(exit->to,at);
    PreparationClosureSource source{a,incoming};const PreparationSpecialization specialize{&source,PreparationClosureSource::Resolve};
    std::sort(fixed.begin(),fixed.end(),[](const auto&x,const auto&y){return x.owner<y.owner||(x.owner==y.owner&&x.effects.begin<y.effects.begin);});
    std::set<std::pair<uint32_t,uint32_t>>seen;std::vector<BranchedUniformPreparationEffects>out;unsigned attempts=0;
    for(size_t i=1;i<fixed.size();++i){const auto&left=fixed[i-1];const auto&right=fixed[i];
        if(left.owner!=right.owner||left.effects.end>right.effects.begin||right.effects.begin-left.effects.end>256||right.effects.end-left.effects.begin>4096)continue;
        const auto body=a.Body(left.owner);std::vector<uint32_t>starts,ends;
        for(auto at:body)if(const auto*in=a.InsnAt(at);in&&in->flow==Flow::Jcc&&in->target>at){
            if(at<=left.effects.begin&&left.effects.begin-at<=256)starts.push_back(at);
            if(in->target>=right.effects.end&&in->target-right.effects.end<=256)ends.push_back(in->target);
        }
        std::sort(ends.begin(),ends.end());ends.erase(std::unique(ends.begin(),ends.end()),ends.end());
        for(auto begin:starts)for(auto end:ends){
            if(end<=begin||end-begin>4096||!seen.emplace(begin,end).second)continue;if(++attempts>256)return out;
            bool barrier=false;for(auto entry:a.functions)if(entry>begin&&entry<end)barrier=true;
            for(auto entry:a.continuations)if(entry>=begin&&entry<end)barrier=true;
            for(const auto&[entry,h]:a.cfg.hooks)if(entry>=begin&&entry<end)barrier=true;
            for(auto p=incoming.upper_bound(begin);p!=incoming.end()&&p->first<end;++p)if(p->second<begin||p->second>=end)barrier=true;
            if(barrier)continue;const auto offset=a.img.Offset(begin);const auto*section=a.img.SectionAt(begin);
            if(offset<0||!section||uint64_t(end)>uint64_t(section->va)+section->rsize||uint64_t(offset)+end-begin>a.img.file.size())continue;
            auto proof=AnalyzeBranchedPreparationEffects(std::span(a.img.file.data()+offset,end-begin),begin,writer->second,leaves,specialize);
            if(!proof||proof->paths.size()<2)continue;size_t largest=0;bool covered=true;
            for(const auto&path:proof->paths){largest=std::max(largest,path.effects.uploads.size());for(auto step:path.effects.memory.instruction_offsets){
                const auto at=begin+step;const auto*known=a.InsnAt(at);ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                if(!known||!std::binary_search(body.begin(),body.end(),at)||!a.Decode(at,decoded,ops)||known->len!=decoded.length)covered=false;
            }}
            if(covered&&largest>=left.effects.uploads.size()+right.effects.uploads.size())out.push_back({left.owner,std::move(*proof)});
            if(out.size()>=64)return out;
        }
    }return out;
}
} // namespace temp_recomp
