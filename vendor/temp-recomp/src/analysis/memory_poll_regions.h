// Generic pure image-word polls. No title identities, instruction payloads or hooks.
#pragma once
#include "analysis.h"
#include <map>
#include <set>
namespace temp_recomp {
class MemoryPollRegions {
public:
    struct WaitSite {uint32_t word;ZydisRegister threshold=ZYDIS_REGISTER_NONE;};
    explicit MemoryPollRegions(const Analysis&a):a_(a){
        for(const auto&[pc,flow]:a.insns_){
            if(flow.flow!=Flow::Jcc||flow.target>=pc)continue;
            ZydisDecodedInstruction branch;ZydisDecodedOperand bo[ZYDIS_MAX_OPERAND_COUNT];
            if(!a.Decode(pc,branch,bo)||(branch.mnemonic!=ZYDIS_MNEMONIC_JZ&&branch.mnemonic!=ZYDIS_MNEMONIC_JL))continue;
            const bool zero=branch.mnemonic==ZYDIS_MNEMONIC_JZ;
            const uint32_t begin=flow.target;ZydisDecodedInstruction first;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
            if(!a.Decode(begin,first,op))continue;uint32_t word=0,next=begin+first.length;ZydisRegister threshold=ZYDIS_REGISTER_NONE;
            if(first.mnemonic==ZYDIS_MNEMONIC_CMP&&first.operand_count_visible==2&&Absolute(op[0])){
                if(zero&&op[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE&&op[1].imm.value.u==0){}
                else if(!zero&&op[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[1].size==32&&ZydisRegisterGetClass(op[1].reg.value)==ZYDIS_REGCLASS_GPR32)threshold=op[1].reg.value;
                else continue;
                word=uint32_t(op[0].mem.disp.value);
            }
            else if(zero&&first.mnemonic==ZYDIS_MNEMONIC_MOV&&first.operand_count_visible==2&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].size==32&&Absolute(op[1])){
                ZydisDecodedInstruction test;ZydisDecodedOperand to[ZYDIS_MAX_OPERAND_COUNT];
                if(!a.Decode(next,test,to)||test.mnemonic!=ZYDIS_MNEMONIC_TEST||test.operand_count_visible!=2||to[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||to[1].type!=ZYDIS_OPERAND_TYPE_REGISTER||to[0].reg.value!=op[0].reg.value||to[1].reg.value!=op[0].reg.value||to[0].size!=32||to[1].size!=32)continue;
                next+=test.length;word=uint32_t(op[1].mem.disp.value);
            }else continue;
            auto*section=a.img.SectionAt(word);
            if(next!=pc||!section||!(section->flags&xbe::kWritable)||(word&3)||uint64_t(word)+4>uint64_t(section->va)+section->vsize)continue;
            // Xbox data sections may carry execute permission. Use the declared
            // analysis classification and actual decoded instruction ranges.
            bool code=false;
            for(const auto&name:a.cfg.code_sections)code|=name==section->name;
            for(const auto&prefix:a.cfg.code_prefixes)code|=section->name.rfind(prefix,0)==0;
            for(uint32_t at=word>14?word-14:0;at<uint64_t(word)+4;++at)if(const auto*in=a.InsnAt(at))code|=uint64_t(at)+in->len>word;
            if(code)continue;
            bool interior=false;
            for(uint32_t f:a.functions)interior|=f>begin&&f<=pc;
            for(const auto&[at,h]:a.cfg.hooks)interior|=at>=begin&&at<=pc;
            if(interior)continue;
            if(words_.size()>=64&&!words_.count(word))continue;
            // CMP/JL has no body or register writes: the threshold is stable.
            // The original CMP runs again after every native wait, retaining
            // source flags and the actual exit decision, including signed edges.
            waits_[pc]={word,threshold};words_.insert(word);
        }
        // Notifications are an acceleration, not the condition being waited for.
        // A bounded recheck also observes writes through aliases/other producers.
        // Only replace ordinary complete aligned MOV stores; retain other stores.
        for(const auto&[pc,flow]:a.insns_){
            ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
            if(!a.Decode(pc,in,op)||in.mnemonic!=ZYDIS_MNEMONIC_MOV||in.operand_count_visible!=2||!Absolute(op[0]))continue;
            const uint32_t word=uint32_t(op[0].mem.disp.value);
            if(words_.count(word)&&(op[1].type==ZYDIS_OPERAND_TYPE_REGISTER||op[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE))publications_[pc]=word;
        }
    }
    void Exclude(uint32_t word){
        words_.erase(word);
        std::erase_if(waits_,[&](const auto&row){return row.second.word==word;});
        std::erase_if(publications_,[&](const auto&row){return row.second==word;});
    }
    const WaitSite* Wait(uint32_t pc)const{auto it=waits_.find(pc);return it==waits_.end()?nullptr:&it->second;}
    uint32_t Publish(uint32_t pc)const{auto it=publications_.find(pc);return it==publications_.end()?0:it->second;}
private:
    static bool Absolute(const ZydisDecodedOperand&o){return o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32&&o.mem.base==ZYDIS_REGISTER_NONE&&o.mem.index==ZYDIS_REGISTER_NONE&&o.mem.segment!=ZYDIS_REGISTER_FS&&o.mem.segment!=ZYDIS_REGISTER_GS;}
    const Analysis&a_;std::set<uint32_t>words_;std::map<uint32_t,WaitSite>waits_;std::map<uint32_t,uint32_t>publications_;
};
} // namespace temp_recomp
