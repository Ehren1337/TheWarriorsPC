#pragma once
#include "analysis.h"
#include "presentation_setup_tail.h"
#include <algorithm>
namespace temp_recomp {
// Only original straight-line instructions remain under the lexical lock. No
// calls, branches, hooks, alternate entries or exception continuations may enter.
class PresentationSetupRegions {
public:
    explicit PresentationSetupRegions(const Analysis& an):an_(an){
        if(!an.cfg.native_presentation_setup)return;
        auto push=an.cfg.layout.find("CDevice_Push"),limit=an.cfg.layout.find("CDevice_PushThreshold"),back=an.cfg.layout.find("CDevice_BackBuffer"),size=an.cfg.layout.find("CDevice_Size");
        if(!an.cfg.data.count("D3D_Device") || push==an.cfg.layout.end() || push->second!=0 ||
           limit==an.cfg.layout.end() || limit->second!=4 || back==an.cfg.layout.end() ||
           back->second<8 || size==an.cfg.layout.end() || back->second>size->second)return;
        count_offset_=back->second-4;
        forbidden_=an.functions;forbidden_.insert(an.continuations.begin(),an.continuations.end());
        for(const auto&[va,in]:an.insns_)if(in.flow==Flow::Jmp||in.flow==Flow::Jcc)forbidden_.insert(in.target);
        for(const auto&[va,table]:an.jump_tables)forbidden_.insert(table.targets.begin(),table.targets.end());
        for(const auto&[va,hook]:an.cfg.hooks){
            hooks_.insert(va);forbidden_.insert(va);
            for(auto* exit:{&hook.on_true,&hook.on_false})if(exit->set&&!exit->ret)forbidden_.insert(exit->to);
        }
    }
    std::vector<PresentationSetupTail> Find(uint32_t entry)const{
    const Analysis&an=an_;std::vector<PresentationSetupTail> result;
    if(!count_offset_||an.cfg.trace.count(entry))return result;
    const auto body=an.Body(entry);
    std::optional<std::set<uint32_t>> members;
    for(uint32_t va:body){
        const auto offset=an.img.Offset(va);const auto* section=an.img.SectionAt(va);
        if(offset<0||!section||uint64_t(offset)+PresentationSetupTail::code_bytes>an.img.file.size()||
           uint64_t(va)+PresentationSetupTail::code_bytes>uint64_t(section->va)+section->rsize)continue;
        if(an.img.file[offset]!=0x8b||an.img.file[offset+1]!=0x8e)continue;
        auto match=RecognizePresentationSetupTail(std::span(an.img.file.data()+offset,PresentationSetupTail::code_bytes),va,count_offset_);
        if(!match)continue;
        if(!members)members.emplace(body.begin(),body.end());
        bool blocked=false;
        auto target=forbidden_.upper_bound(va);if(target!=forbidden_.end()&&*target<match->end)blocked=true;
        auto hook=hooks_.lower_bound(va);if(hook!=hooks_.end()&&*hook<match->end)blocked=true;
        for(const auto&[name,at]:an.cfg.data)if(at>=va&&at<match->end)blocked=true;
        for(const auto&[name,at]:an.cfg.symbols)if(at>va&&at<match->end)blocked=true;
        uint32_t next=va,count=0;
        while(next<match->end){
            const Insn* in=an.InsnAt(next);
            if(!members->count(next)||!in||!in->len||
               (next+in->len==match->end?in->flow!=Flow::Ret:in->flow!=Flow::Normal)){blocked=true;break;}
            next+=in->len;++count;
        }
        if(!blocked&&next==match->end&&count==14)result.push_back(*match);
    }
    return result;
    }
private:
    const Analysis&an_;
    uint32_t count_offset_=0;
    std::set<uint32_t> forbidden_,hooks_;
};
inline std::vector<PresentationSetupTail> FindPresentationSetupTails(const Analysis&an,uint32_t entry){
    return PresentationSetupRegions(an).Find(entry);
}
} // namespace temp_recomp
