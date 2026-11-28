// Conservative local argument facts. Recognition only;never installs a hook.
// Does NOT prove memory ownership,backing lifetime,DF or source/header separation.
// A native emitter must still establish the required runtime address domains.
#pragma once
#include "analysis.h"
#include "inline_constant_writer.h"
#include <algorithm>
#include <map>
#include <optional>
namespace temp_recomp {
struct UniformStackCall {uint32_t caller,call,first,words,source_from_callee_stack;uint32_t begin=0,return_pc=0;};
// A source/address fact only: unknown register/count values are not GPU
// admission. A native consumer must validate the actual arguments and lifetime.
struct UniformStackSourceCall {
    uint32_t caller,call,source_from_callee_stack;uint32_t begin=0,return_pc=0;
    std::optional<uint32_t> first,words;
};
namespace uniform_stack_detail {
struct Value {
    enum Kind {Unknown,Constant,Stack} kind=Unknown;
    int64_t value=0;
    static Value C(uint32_t v){return {Constant,v};}
    static Value S(int64_t v){return v>=-1048576&&v<=1048576?Value{Stack,v}:Value{};}
};
inline int Index(ZydisRegister r) {
    switch(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,r)) {
    case ZYDIS_REGISTER_EAX:return 0;case ZYDIS_REGISTER_ECX:return 1;case ZYDIS_REGISTER_EDX:return 2;
    case ZYDIS_REGISTER_EBX:return 3;case ZYDIS_REGISTER_ESP:return 4;case ZYDIS_REGISTER_EBP:return 5;
    case ZYDIS_REGISTER_ESI:return 6;case ZYDIS_REGISTER_EDI:return 7;default:return -1;}
}
class Facts {
    Value regs_[8]{};int64_t sp_=0;std::map<int64_t,Value> slots_;
    Value Reg(ZydisRegister r)const {int n=Index(r);return n==4?Value::S(sp_):n<0?Value{}:regs_[n];}
    std::optional<int64_t> Address(const ZydisDecodedOperand&o)const {
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY||o.mem.index!=ZYDIS_REGISTER_NONE)return {};
        if(o.mem.segment!=ZYDIS_REGISTER_NONE&&o.mem.segment!=ZYDIS_REGISTER_DS&&o.mem.segment!=ZYDIS_REGISTER_SS)return {};
        auto v=Reg(o.mem.base);if(v.kind!=Value::Stack)return {};
        return v.value+o.mem.disp.value;
    }
    Value Read(const ZydisDecodedOperand&o)const {
        if(o.type==ZYDIS_OPERAND_TYPE_REGISTER&&o.size==32)return Reg(o.reg.value);
        if(o.type==ZYDIS_OPERAND_TYPE_IMMEDIATE)return Value::C(uint32_t(o.imm.is_signed?o.imm.value.s:o.imm.value.u));
        if(o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32)if(auto a=Address(o)){auto p=slots_.find(*a);if(p!=slots_.end())return p->second;}
        return {};
    }
    void Erase(int64_t at,unsigned bytes) {
        for(auto i=slots_.begin();i!=slots_.end();)if(i->first<at+bytes&&at<i->first+4)i=slots_.erase(i);else++i;
    }
public:
    void Reset(){for(auto&r:regs_)r={};sp_=0;slots_.clear();}
    std::optional<UniformStackCall> Call(uint32_t owner,uint32_t at)const {
        auto first=slots_.find(sp_),source=slots_.find(sp_+4);auto count=regs_[0];
        if(first==slots_.end()||source==slots_.end()||first->second.kind!=Value::Constant||source->second.kind!=Value::Stack||count.kind!=Value::Constant)return {};
        uint32_t f=uint32_t(first->second.value)+96u,n=uint32_t(count.value);
        int64_t delta=source->second.value-(sp_-4);
        if(!n||(n&3)||f>=192||n>4*(192-f)||delta<12||delta+int64_t(n)*4>65536)return {};
        return UniformStackCall{owner,at,f,n,uint32_t(delta)};
    }
    std::optional<UniformStackSourceCall> SourceCall(uint32_t owner,uint32_t at)const {
        const auto first=slots_.find(sp_),source=slots_.find(sp_+4);
        if(first==slots_.end()||source==slots_.end()||source->second.kind!=Value::Stack)return {};
        std::optional<uint32_t>f,n;
        if(first->second.kind==Value::Constant){f=uint32_t(first->second.value)+96u;if(*f>=192)return {};}
        if(regs_[0].kind==Value::Constant){n=uint32_t(regs_[0].value);if(!*n||(*n&3)||*n>4*(192-f.value_or(0)))return {};}
        const int64_t delta=source->second.value-(sp_-4),max_words=n.value_or(192u*4);
        if(delta<12||delta+max_words*4>65536)return {};
        return UniformStackSourceCall{owner,at,uint32_t(delta),0,0,f,n};
    }
    void Step(const ZydisDecodedInstruction&in,const ZydisDecodedOperand*op) {
        // A REP write's operand width is one element,not its full memory span.
        // Never let an unknown repeat count preserve stale argument-slot facts.
        if(in.attributes&(ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE)){Reset();return;}
        if(in.mnemonic==ZYDIS_MNEMONIC_PUSH&&in.operand_count_visible==1&&in.operand_width==32&&
           (op[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE||op[0].size==32)) {
            auto v=Read(op[0]);sp_-=4;if(sp_<-1048576){Reset();return;}Erase(sp_,4);slots_[sp_]=v;return;
        }
        if(in.mnemonic==ZYDIS_MNEMONIC_POP&&in.operand_count_visible==1&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].size==32&&Index(op[0].reg.value)!=4) {
            auto i=slots_.find(sp_);Value v=i==slots_.end()?Value{}:i->second;int index=Index(op[0].reg.value);
            if(index>=0)regs_[index]=v;Erase(sp_,4);sp_+=4;return;
        }
        Value assigned;bool assign=false;
        if(in.operand_count_visible>=2&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].size==32) {
            if(in.mnemonic==ZYDIS_MNEMONIC_MOV){assigned=Read(op[1]);assign=true;}
            if(in.mnemonic==ZYDIS_MNEMONIC_LEA){if(auto a=Address(op[1]))assigned=Value::S(*a);assign=true;}
            if((in.mnemonic==ZYDIS_MNEMONIC_ADD||in.mnemonic==ZYDIS_MNEMONIC_SUB)&&op[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                auto a=Read(op[0]),b=Read(op[1]);int64_t n=int32_t(uint32_t(b.value));if(in.mnemonic==ZYDIS_MNEMONIC_SUB)n=-n;
                if(a.kind==Value::Stack)assigned=Value::S(a.value+n);else if(a.kind==Value::Constant)assigned=Value::C(uint32_t(a.value+n));assign=true;
            }
            if(in.mnemonic==ZYDIS_MNEMONIC_XOR&&op[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].reg.value==op[1].reg.value){assigned=Value::C(0);assign=true;}
        }
        // Capture a MOV value before invalidating an overlapping destination.
        Value stored;bool store=in.mnemonic==ZYDIS_MNEMONIC_MOV&&in.operand_count_visible==2&&op[0].type==ZYDIS_OPERAND_TYPE_MEMORY&&op[0].size==32;
        if(store)stored=Read(op[1]);
        for(unsigned i=0;i<in.operand_count;++i)if(op[i].actions&ZYDIS_OPERAND_ACTION_MASK_WRITE) {
            if(op[i].type==ZYDIS_OPERAND_TYPE_MEMORY){if(!op[i].size)slots_.clear();else if(auto a=Address(op[i])){Erase(*a,(op[i].size+7)/8);if(store&&i==0)slots_[*a]=stored;}else slots_.clear();}
            if(op[i].type==ZYDIS_OPERAND_TYPE_REGISTER){int n=Index(op[i].reg.value);if(n==4){if(assign&&i==0&&assigned.kind==Value::Stack)sp_=assigned.value;else {Reset();return;}}else if(n>=0)regs_[n]={};}
        }
        if(assign&&Index(op[0].reg.value)>=0&&Index(op[0].reg.value)!=4)regs_[Index(op[0].reg.value)]=assigned;
    }
};
} // namespace uniform_stack_detail
namespace uniform_stack_detail {
template<class Proof,class Capture,class Conflict>
inline std::vector<Proof> FindUniformStackProofs(const Analysis&a,Capture capture,Conflict conflict) {
    auto writer=a.cfg.symbols.find("TEMP_InlineVertexConstantWriter"),space=a.cfg.symbols.find("D3DDevice_MakeSpace");
    if(writer==a.cfg.symbols.end()||space==a.cfg.symbols.end()||!writer->second||!space->second)return {};
    auto offset=a.img.Offset(writer->second);auto*section=a.img.SectionAt(writer->second);
    if(offset<0||!section||uint64_t(offset)+121>a.img.file.size()||uint64_t(writer->second)+121>uint64_t(section->va)+section->rsize)return {};
    std::span<const uint8_t>code(a.img.file.data()+offset,121);
    if(!RecognizeInlineConstantWriter(code,writer->second,InlineWriterWord(code,16),InlineWriterWord(code,22),space->second)||a.cfg.trace.count(writer->second))return {};
    for(const auto&[at,h]:a.cfg.hooks)if(at>=writer->second&&at<writer->second+121)return {};
    std::set<uint32_t> boundaries=a.functions;boundaries.insert(a.continuations.begin(),a.continuations.end());
    std::unordered_map<uint32_t,unsigned> incoming;incoming.reserve(a.insns_.size());
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)boundaries.insert(in.target);
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Normal||in.flow==Flow::Jcc||in.flow==Flow::Call||in.flow==Flow::CallIndirect)
        if(++incoming[at+in.len]>1)boundaries.insert(at+in.len);
    for(const auto&[at,h]:a.cfg.hooks)for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)boundaries.insert(exit->to);
    for(const auto&[at,jt]:a.jump_tables)boundaries.insert(jt.targets.begin(),jt.targets.end());
    std::map<uint32_t,Proof>found;std::set<uint32_t>conflicts,blocked;
    // A shared tail must not regain a binding through a second untraced owner.
    auto block_tail=[&](uint32_t entry){
        std::vector<uint32_t>pending{entry};
        while(!pending.empty()){
            const auto at=pending.back();pending.pop_back();if(!blocked.insert(at).second)continue;
            auto in=a.InsnAt(at);if(!in)continue;
            if(auto h=a.cfg.hooks.find(at);h!=a.cfg.hooks.end())for(auto*exit:{&h->second.on_true,&h->second.on_false})if(exit->set&&!exit->ret)pending.push_back(exit->to);
            if(in->flow==Flow::Normal||in->flow==Flow::Jcc||in->flow==Flow::Call||in->flow==Flow::CallIndirect)pending.push_back(at+in->len);
            if(in->flow==Flow::Jcc||in->flow==Flow::Jmp)pending.push_back(in->target);
            if(in->flow==Flow::JmpIndirect)if(auto j=a.jump_tables.find(at);j!=a.jump_tables.end())for(auto to:j->second.targets)pending.push_back(to);
        }
    };
    for(uint32_t owner:a.functions){auto body=a.Body(owner);bool excluded=a.cfg.trace.count(owner);
        for(const auto&[at,h]:a.cfg.hooks)if(std::binary_search(body.begin(),body.end(),at))excluded=true;
        if(excluded)block_tail(owner);
    }
    for(uint32_t owner:a.functions){
        if(a.cfg.trace.count(owner))continue;auto body=a.Body(owner);if(body.empty())continue;
        bool hooked=false;for(const auto&[at,h]:a.cfg.hooks)if(std::binary_search(body.begin(),body.end(),at)){hooked=true;break;}if(hooked)continue;
        uniform_stack_detail::Facts facts;uint32_t next=owner,begin=owner;
        for(uint32_t at:body){
            if(at!=next||boundaries.count(at)){facts.Reset();begin=at;}auto*flow=a.InsnAt(at);
            ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
            if(!flow||!a.Decode(at,in,op)){facts.Reset();next=0;continue;}next=at+in.length;
            if(flow->flow==Flow::Call&&flow->target==writer->second)if(auto proof=capture(facts,owner,at)){
                proof->begin=begin;proof->return_pc=at+in.length;
                auto[p,new_entry]=found.emplace(at,*proof);
                if(!new_entry&&(conflict(p->second,*proof)))conflicts.insert(at);
            }
            if(flow->flow!=Flow::Normal){facts.Reset();begin=next;}else facts.Step(in,op);
        }
    }
    std::vector<Proof>result;for(const auto&[at,proof]:found)if(!conflicts.count(at)&&!blocked.count(at))result.push_back(proof);return result;
}
 } // namespace uniform_stack_detail
inline std::vector<UniformStackCall> FindUniformStackCalls(const Analysis&a) {
    return uniform_stack_detail::FindUniformStackProofs<UniformStackCall>(a,
        [](const auto&f,uint32_t owner,uint32_t at){return f.Call(owner,at);},
        [](const auto&a,const auto&b){return a.first!=b.first||a.words!=b.words||a.source_from_callee_stack!=b.source_from_callee_stack;});
}
inline std::vector<UniformStackSourceCall> FindUniformStackSources(const Analysis&a) {
    return uniform_stack_detail::FindUniformStackProofs<UniformStackSourceCall>(a,
        [](const auto&f,uint32_t owner,uint32_t at){return f.SourceCall(owner,at);},
        [](const auto&a,const auto&b){return a.first!=b.first||a.words!=b.words||a.source_from_callee_stack!=b.source_from_callee_stack;});
}
} // namespace temp_recomp
