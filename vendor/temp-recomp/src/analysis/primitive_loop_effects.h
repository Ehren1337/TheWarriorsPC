// Offline footprint/schedule proof for one counted immediate-vertex loop.
// This is not runtime binding, object ownership, or replacement arithmetic.
#pragma once
#include "vertex_attribute_writer.h"
#include "primitive_loop_limits.h"
#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <vector>
namespace temp_recomp {
struct PrimitiveWriterTarget {uint32_t entry;VertexAttributeWriterKind kind;};
struct PrimitiveLoopRead {int32_t offset;uint32_t bytes,alignment;bool operator==(const PrimitiveLoopRead&)const=default;};
struct PrimitiveLoopGlobal {uint32_t address,bytes,alignment;bool operator==(const PrimitiveLoopGlobal&)const=default;};
struct PrimitiveLoopRootWitness {unsigned source,register_index;int32_t word_from_stack,offset;bool operator==(const PrimitiveLoopRootWitness&)const=default;};
struct PrimitiveLoopCall {uint32_t call,target;VertexAttributeWriterKind kind;uint32_t slot;int32_t callee_stack;std::vector<PrimitiveLoopRootWitness>roots;bool operator==(const PrimitiveLoopCall&)const=default;};
struct PrimitiveLoopSource {unsigned register_index;uint32_t stride;int32_t bias;std::vector<PrimitiveLoopRead>reads;
    bool stack_root=false,nullable=false;int32_t word_from_stack=0,presence_word_from_stack=0;bool presence_from_root=false;
};
struct PrimitiveLoopEffects {
    uint32_t entry,begin,end,loop_begin,loop_end,primitive,stride;
    unsigned counter_register,source_register,input_count_register;
    int32_t source_word_from_scope_stack,frame_begin;uint32_t frame_bytes;
    std::vector<PrimitiveLoopRead>source_reads;
    std::vector<PrimitiveLoopGlobal>globals;
    std::vector<std::vector<PrimitiveLoopCall>>schedules;
    bool uses_x87=false,uses_sse=false;
    bool stable_fp_control=false; // Set only after strict instruction/call proof succeeds.
    bool source_from_register=false;int32_t source_register_bias=0;
    uint32_t fixed_vertices=0; // Non-looping, fully bounded writer sequence.
    uint32_t vertices_per_iteration=1;
    bool stack_count=false;int32_t count_word_from_scope_stack=0;
    std::vector<PrimitiveLoopSource>sources;
    bool indexed_count=false;std::vector<uint32_t>schedule_source_masks;bool witnessed_sources=false;
};
// This selection only chooses an immutable call-mask representation. Full
// instruction/footprint proof and runtime admission remain required.
inline bool PrimitiveCallsCanPrepare(const PrimitiveLoopEffects&r){
    if(!r.sources.empty()||r.indexed_count||r.witnessed_sources||r.schedules.empty()||r.schedules.size()>kPrimitiveMaxSchedules)return false;
    std::map<uint32_t,std::tuple<uint32_t,VertexAttributeWriterKind,uint32_t,int32_t>>calls;
    for(const auto&schedule:r.schedules){
        if(schedule.empty()||schedule.size()>kPrimitiveMaxCalls)return false;
        for(const auto&c:schedule){
            if(!c.roots.empty())return false;
            auto signature=std::tuple{c.target,c.kind,c.slot,c.callee_stack};
            auto[it,inserted]=calls.emplace(c.call,signature);
            if(!inserted&&it->second!=signature)return false;
        }
    }return !calls.empty();
}
namespace primitive_loop_detail {
inline int Reg(ZydisRegister r){switch(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,r)){
case ZYDIS_REGISTER_EAX:return 0;case ZYDIS_REGISTER_ECX:return 1;case ZYDIS_REGISTER_EDX:return 2;case ZYDIS_REGISTER_EBX:return 3;
case ZYDIS_REGISTER_ESP:return 4;case ZYDIS_REGISTER_EBP:return 5;case ZYDIS_REGISTER_ESI:return 6;case ZYDIS_REGISTER_EDI:return 7;default:return -1;}}
inline bool Saved(int n){return n==3||n==5||n==6||n==7;}
struct Instruction {uint32_t at;ZydisDecodedInstruction in;std::array<ZydisDecodedOperand,ZYDIS_MAX_OPERAND_COUNT>op;};
struct Value {enum Kind{Unknown,Constant,Source,Count,Entry,Index}kind=Unknown;int64_t value=0;unsigned root=0;bool operator==(const Value&)const=default;};
struct WitnessSnapshot {std::array<Value,8>regs;std::map<int32_t,Value>stack;std::set<int32_t>poisoned_words;};
struct State {uint32_t pc;int32_t sp=0;std::array<Value,8>regs{};std::map<int32_t,Value>stack;std::vector<PrimitiveLoopCall>calls;unsigned steps=0;
    uint32_t presence_known=0,presence_nonzero=0,test_pc=0;
    std::vector<std::pair<uint32_t,unsigned>>guard_ends;
    std::set<int32_t>poisoned_words;std::vector<WitnessSnapshot>witnesses;
};
inline Value Shift(Value a,int64_t n){if(a.kind==Value::Unknown||(a.kind==Value::Entry&&n))return {};a.value+=n;if(a.kind==Value::Constant)a.value=uint32_t(a.value);else if(a.value<-65536||a.value>65536)return {};return a;}
// Identity alignment is allowed only under a verified skipped entry prefix.
inline bool AlignmentNop(const Instruction&i){
    if(i.in.mnemonic==ZYDIS_MNEMONIC_NOP)return true;
    const auto&o=i.op;
    return i.in.mnemonic==ZYDIS_MNEMONIC_LEA&&i.in.operand_count_visible==2&&
        o[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&o[0].size==32&&Reg(o[0].reg.value)>=0&&
        o[1].type==ZYDIS_OPERAND_TYPE_MEMORY&&o[1].mem.base==o[0].reg.value&&
        o[1].mem.index==ZYDIS_REGISTER_NONE&&!o[1].mem.disp.value;
}
class Analyzer {
    std::map<uint32_t,Instruction>ins_;std::span<const PrimitiveWriterTarget>writers_;PrimitiveLoopEffects out_{};
    bool multiple_sources_=false,indexed_sources_=false,witnessed_sources_=false;
    std::array<bool,8>root_reads_guarded_{};
    std::array<int32_t,8>root_words_{},root_guards_{};
    std::array<uint32_t,8>source_strides_{};std::array<std::vector<PrimitiveLoopRead>,8>source_reads_;
    int32_t scope_sp_=0,loop_sp_=0;int64_t source_bias_=0;uint32_t latch_=0;
    int64_t low_=0,high_=0;bool have_frame_=false;std::vector<std::pair<int64_t,uint32_t>>stack_writes_;
    static uint32_t Target(const Instruction&i){return i.at+i.in.length+uint32_t(i.op[0].imm.value.s);}
    static bool Immediate(const Instruction&i){return i.in.operand_count_visible==1&&i.op[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE&&i.in.operand_width==32;}
    static bool Full(const ZydisDecodedOperand&o){return o.type==ZYDIS_OPERAND_TYPE_REGISTER&&o.size==32&&Reg(o.reg.value)>=0;}
    Value Read(const State&s,const ZydisDecodedOperand&o){
        if(o.type==ZYDIS_OPERAND_TYPE_IMMEDIATE)return {Value::Constant,uint32_t(o.imm.value.u)};
        if(Full(o))return s.regs[Reg(o.reg.value)];
        if(o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.mem.base==ZYDIS_REGISTER_ESP&&o.mem.index==ZYDIS_REGISTER_NONE&&o.size==32){auto p=s.stack.find(s.sp+int32_t(o.mem.disp.value));if(p!=s.stack.end())return p->second;
            const int64_t word=int64_t(s.sp)+o.mem.disp.value;
            if((indexed_sources_||witnessed_sources_)&&word>=0&&word<=4096&&!(word&3)&&(!witnessed_sources_||!s.poisoned_words.count(int32_t(word)))){
                for(unsigned root=0;root<8;++root)if((!Saved(int(root))||(witnessed_sources_&&root==out_.counter_register))&&root_words_[root]==word)return {Value::Source,0,root};
                for(unsigned root=0;root<8;++root)if((!Saved(int(root))||(witnessed_sources_&&root==out_.counter_register))&&root_words_[root]==INT32_MIN){root_words_[root]=int32_t(word);return {Value::Source,0,root};}
            }
        }
        return {};
    }
    void Erase(State&s,int64_t a,uint32_t n){
        if(witnessed_sources_)for(int64_t word=(a>=0?a/4:(a-3)/4)*4;word<a+int64_t(n);word+=4)s.poisoned_words.insert(int32_t(word));
        for(auto p=s.stack.begin();p!=s.stack.end();)if(p->first<a+n&&a<p->first+4)p=s.stack.erase(p);else++p;}
    bool Frame(int64_t a,uint32_t n,bool write=false){if(write)stack_writes_.emplace_back(a,n);a-=scope_sp_;if(!n||a<-65536||a+int64_t(n)>65536)return false;
        if(!have_frame_){low_=a;high_=a+n;have_frame_=true;}else{low_=std::min(low_,a);high_=std::max(high_,a+n);}return true;}
    bool Memory(State&s,const Instruction&i,const ZydisDecodedOperand&o){
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY||i.in.mnemonic==ZYDIS_MNEMONIC_LEA)return true;
        if((o.mem.index!=ZYDIS_REGISTER_NONE&&!indexed_sources_)||(o.mem.segment!=ZYDIS_REGISTER_DS&&o.mem.segment!=ZYDIS_REGISTER_SS&&o.mem.segment!=ZYDIS_REGISTER_NONE)||!o.size)return false;
        const bool wr=(o.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)!=0,rd=(o.actions&ZYDIS_OPERAND_ACTION_MASK_READ)!=0;
        const uint32_t n=(o.size+7)/8,alignment=i.in.mnemonic==ZYDIS_MNEMONIC_MOVAPS?16:1;
        if(n>16||(!rd&&!wr))return false;
        if(o.mem.base==ZYDIS_REGISTER_ESP){if(o.mem.index!=ZYDIS_REGISTER_NONE)return false;const int64_t a=s.sp+o.mem.disp.value;if(!Frame(a,n,wr))return false;if(wr)Erase(s,a,n);return true;}
        if(wr)return false;
        if(o.mem.base==ZYDIS_REGISTER_NONE){if(o.mem.index!=ZYDIS_REGISTER_NONE)return false;const int64_t a=o.mem.disp.value;if(a<0||uint64_t(a)+n>UINT32_MAX||a%alignment)return false;out_.globals.push_back({uint32_t(a),n,alignment});return true;}
        const int base=Reg(o.mem.base);if(base<0||s.regs[base].kind!=Value::Source)return false;
        const int64_t a=s.regs[base].value+o.mem.disp.value;
        if(witnessed_sources_){
            const unsigned root=s.regs[base].root;if(root>=8||a<-4096||a+int64_t(n)>8192)return false;
            const uint32_t bit=1u<<root;if((s.presence_known&bit)&&!(s.presence_nonzero&bit))return false;
            root_reads_guarded_[root]=root_reads_guarded_[root]&&bool(s.presence_known&s.presence_nonzero&bit);
            source_reads_[root].push_back({int32_t(a),n,alignment});return true;
        }
        if(indexed_sources_){
            const unsigned root=s.regs[base].root;if(root>=8||a<-4096||a+int64_t(n)>8192)return false;
            if(o.mem.index!=ZYDIS_REGISTER_NONE){const int index=Reg(o.mem.index);
                if(index!=int(out_.counter_register)||s.regs[index]!=Value{Value::Index,0,out_.counter_register}||root_words_[root]==INT32_MIN||
                    (o.mem.scale!=4&&o.mem.scale!=8))return false;
                if(source_strides_[root]&&source_strides_[root]!=o.mem.scale)return false;source_strides_[root]=o.mem.scale;
            }
            int32_t guard=INT32_MAX;
            if(!s.guard_ends.empty())guard=root_words_[s.guard_ends.back().second];
            if(root_words_[root]!=INT32_MIN&&guard!=INT32_MAX&&guard!=root_words_[root])return false;
            if(root_guards_[root]==INT32_MIN)root_guards_[root]=guard;else if(root_guards_[root]!=guard)return false;
            if(root_words_[root]!=INT32_MIN&&(s.presence_known&(1u<<root))&&!(s.presence_nonzero&(1u<<root)))return false;
            if(source_strides_[root]%alignment)return false;
            source_reads_[root].push_back({int32_t(a),n,alignment});return true;
        }
        if(multiple_sources_){
            const auto root=s.regs[base].root;
            if(!Saved(int(root))||a<-4096||a+int64_t(n)>8192||source_strides_[root]%alignment)return false;
            source_reads_[root].push_back({int32_t(a),n,alignment});return true;
        }
        if(out_.source_from_register){if(a<-4096||a+int64_t(n)>8192||out_.stride%alignment)return false;}
        else if(a<0||a+int64_t(n)>out_.stride||out_.stride%alignment)return false;
        out_.source_reads.push_back({int32_t(a),n,alignment});return true;
    }
    bool Normal(State&s,const Instruction&i,bool prefix=false){
        const auto&in=i.in;const auto&o=i.op;const auto m=in.mnemonic;
        if(m==ZYDIS_MNEMONIC_PUSH){if(in.operand_width!=32||in.operand_count_visible!=1||s.sp<-65532||(!prefix&&!Memory(s,i,o[0])))return false;auto v=Read(s,o[0]);s.sp-=4;Erase(s,s.sp,4);s.stack[s.sp]=v;return prefix||Frame(s.sp,4,true);}
        if(m==ZYDIS_MNEMONIC_POP){if(in.operand_count_visible!=1||!Full(o[0])||Reg(o[0].reg.value)==4)return false;auto p=s.stack.find(s.sp);s.regs[Reg(o[0].reg.value)]=p==s.stack.end()?Value{}:p->second;if(!prefix&&!Frame(s.sp,4))return false;s.sp+=4;return true;}
        switch(m){
        case ZYDIS_MNEMONIC_INC:if(!indexed_sources_)return false;break;
        case ZYDIS_MNEMONIC_CVTSI2SS:if(!witnessed_sources_)return false;break;
        case ZYDIS_MNEMONIC_NOP:case ZYDIS_MNEMONIC_MOV:case ZYDIS_MNEMONIC_MOVZX:case ZYDIS_MNEMONIC_MOVSX:case ZYDIS_MNEMONIC_LEA:
        case ZYDIS_MNEMONIC_XOR:case ZYDIS_MNEMONIC_AND:case ZYDIS_MNEMONIC_OR:case ZYDIS_MNEMONIC_SHL:case ZYDIS_MNEMONIC_SHR:case ZYDIS_MNEMONIC_SAR:
        case ZYDIS_MNEMONIC_ADD:case ZYDIS_MNEMONIC_SUB:case ZYDIS_MNEMONIC_CMP:case ZYDIS_MNEMONIC_TEST:case ZYDIS_MNEMONIC_DEC:case ZYDIS_MNEMONIC_LAHF:
        case ZYDIS_MNEMONIC_FILD:case ZYDIS_MNEMONIC_FLD:case ZYDIS_MNEMONIC_FST:case ZYDIS_MNEMONIC_FSTP:case ZYDIS_MNEMONIC_FMUL:
        case ZYDIS_MNEMONIC_FCHS:case ZYDIS_MNEMONIC_FADD:case ZYDIS_MNEMONIC_FADDP:case ZYDIS_MNEMONIC_FSQRT:case ZYDIS_MNEMONIC_FUCOMIP:
        case ZYDIS_MNEMONIC_MOVSS:case ZYDIS_MNEMONIC_MOVAPS:case ZYDIS_MNEMONIC_MULSS:case ZYDIS_MNEMONIC_DIVSS:case ZYDIS_MNEMONIC_ADDSS:break;
        default:return false;
        }
        bool assign=false;Value assigned;
        if(in.operand_count_visible>=2&&Full(o[0])){
            if(m==ZYDIS_MNEMONIC_MOV){assigned=Read(s,o[1]);assign=true;}
            else if((m==ZYDIS_MNEMONIC_ADD||m==ZYDIS_MNEMONIC_SUB)&&o[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE){assigned=Shift(Read(s,o[0]),(m==ZYDIS_MNEMONIC_ADD?1:-1)*int64_t(int32_t(o[1].imm.value.u)));assign=true;}
            else if(m==ZYDIS_MNEMONIC_XOR&&o[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&o[0].reg.value==o[1].reg.value){assigned={Value::Constant,0};assign=true;}
            else if(m==ZYDIS_MNEMONIC_LEA&&o[1].mem.index==ZYDIS_REGISTER_NONE){const int n=Reg(o[1].mem.base);if(n>=0)assigned=Shift(s.regs[n],o[1].mem.disp.value);assign=true;}
        }
        if((m==ZYDIS_MNEMONIC_DEC||(indexed_sources_&&m==ZYDIS_MNEMONIC_INC))&&Full(o[0])){assigned=Shift(Read(s,o[0]),m==ZYDIS_MNEMONIC_INC?1:-1);assign=true;}
        Value stored;const bool store=m==ZYDIS_MNEMONIC_MOV&&in.operand_count_visible==2&&o[0].type==ZYDIS_OPERAND_TYPE_MEMORY&&o[0].size==32;
        if(store)stored=Read(s,o[1]);
        for(unsigned k=0;k<in.operand_count;++k){
            if(!prefix&&!Memory(s,i,o[k]))return false;
            if((o[k].actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)&&o[k].type==ZYDIS_OPERAND_TYPE_REGISTER){const int n=Reg(o[k].reg.value);if(n>=0){
                if(n==4){if(!Full(o[k])||k||!assign||assigned.kind!=Value::Unknown||
                    (m!=ZYDIS_MNEMONIC_ADD&&m!=ZYDIS_MNEMONIC_SUB)||o[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)return false;
                    const int64_t next=int64_t(s.sp)+(m==ZYDIS_MNEMONIC_ADD?1:-1)*int64_t(int32_t(o[1].imm.value.u));if(next<-65536||next>65536)return false;s.sp=int32_t(next);
                }else s.regs[n]={};
            }}
        }
        if(assign&&Full(o[0])&&Reg(o[0].reg.value)!=4)s.regs[Reg(o[0].reg.value)]=assigned;
        if(store&&o[0].mem.base==ZYDIS_REGISTER_ESP&&o[0].mem.index==ZYDIS_REGISTER_NONE)s.stack[s.sp+int32_t(o[0].mem.disp.value)]=stored;
        if(m>=ZYDIS_MNEMONIC_F2XM1&&m<=ZYDIS_MNEMONIC_FYL2XP1)out_.uses_x87=true;
        if(m==ZYDIS_MNEMONIC_CVTSI2SS||m==ZYDIS_MNEMONIC_MOVSS||m==ZYDIS_MNEMONIC_MOVAPS||m==ZYDIS_MNEMONIC_MULSS||m==ZYDIS_MNEMONIC_DIVSS||m==ZYDIS_MNEMONIC_ADDSS)out_.uses_sse=true;
        return true;
    }
    bool Writer(State&state,const Instruction&i){
        if(witnessed_sources_){if(state.regs[out_.counter_register]!=Value{Value::Count,0})return false;}
        else if(multiple_sources_)for(unsigned r:{3u,5u,6u,7u}){
            const auto expected=indexed_sources_&&r==out_.counter_register?Value{Value::Index,0,r}:Value{Value::Source,0,r};
            if(state.regs[r]!=expected)return false;
        }
        const auto to=Target(i);auto writer=std::find_if(writers_.begin(),writers_.end(),[&](auto w){return w.entry==to;});if(writer==writers_.end())return false;
                    const unsigned kind=unsigned(writer->kind);if(kind>=4)return false;constexpr uint32_t args[]={12,20,20,8};
                    auto arg=state.stack.find(state.sp);if(arg==state.stack.end()||arg->second.kind!=Value::Constant)return false;uint32_t slot=uint32_t(arg->second.value);if(kind==1&&slot==UINT32_MAX)slot=0;if(slot>=16)return false;
                    const uint32_t saved=kind==3?8:4;const int64_t low=int64_t(state.sp)-4-saved-4;
                    if(!Frame(low,args[kind]+4+saved+4)||!Frame(low,4+saved+4,true))return false;state.calls.push_back({i.at,to,writer->kind,slot,state.sp-4-scope_sp_});if(state.calls.size()>kPrimitiveMaxCalls)return false;
                    if(witnessed_sources_)state.witnesses.push_back({state.regs,state.stack,state.poisoned_words});
                    Erase(state,low,4+saved+4);for(int n:{0,1,2})state.regs[n]={};state.sp+=args[kind];
        return true;
    }
    bool AdvancedSources(const State&state)const{
        if(!multiple_sources_)return state.regs[out_.source_register]==Value{Value::Source,source_bias_+out_.stride};
        for(unsigned r:{3u,5u,6u,7u})if(state.regs[r]!=Value{Value::Source,source_strides_[r],r})return false;
        return true;
    }
    std::optional<PrimitiveLoopEffects>AnalyzeBody(State prefix,uint32_t back){
        std::vector<State>todo{prefix};unsigned paths=0,work=0,positions_per_iteration=0;
        while(!todo.empty()){
            State state=std::move(todo.back());todo.pop_back();
            for(;;){if(++work>16384||++state.steps>512)return {};auto found=ins_.find(state.pc);if(found==ins_.end())return {};const auto&i=found->second;const uint32_t next=i.at+i.in.length;
                if(i.at==back){const auto count=out_.stack_count?state.stack.find(out_.count_word_from_scope_stack):state.stack.end();
                    if(state.sp!=loop_sp_||(out_.stack_count?(count==state.stack.end()||count->second!=Value{Value::Count,-1}):state.regs[out_.counter_register]!=Value{Value::Count,-1})||!AdvancedSources(state))return {};
                    const auto positions=unsigned(std::count_if(state.calls.begin(),state.calls.end(),[](auto c){return c.slot==0;}));
                    if(state.calls.size()<2||state.calls.size()>kPrimitiveMaxCalls||state.calls.back().slot!=0||!positions||(positions_per_iteration&&positions_per_iteration!=positions))return {};
                    positions_per_iteration=positions;out_.vertices_per_iteration=positions;
                    if(std::find(out_.schedules.begin(),out_.schedules.end(),state.calls)==out_.schedules.end())out_.schedules.push_back(state.calls);
                    if(++paths>32)return {};break;}
                if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){
                    if(out_.stack_count){auto count=state.stack.find(out_.count_word_from_scope_stack);if(count==state.stack.end()||count->second!=Value{Value::Count,0})return {};}
                    if(!Writer(state,i))return {};
                }else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){
                    const auto to=Target(i);if(to<=i.at||to>=back||todo.size()>=32)return {};auto branch=state;branch.pc=to;todo.push_back(std::move(branch));
                }else if(i.in.mnemonic==ZYDIS_MNEMONIC_JMP){const auto to=Target(i);if(to<=i.at||to>=back)return {};state.pc=to;continue;
                }else if(!Normal(state,i))return {};
                state.pc=next;
            }
        }
        if(out_.source_from_register){
            // A body-only owner ends before the original saved-register tail.
            if(out_.loop_end!=out_.end)return {};
            if(!have_frame_||(!multiple_sources_&&out_.source_reads.empty())||out_.schedules.empty())return {};
        }else{
            // The non-empty path restores only its saved source before joining the
            // zero-count path. The common epilogue restores the caller's stack.
            State tail=prefix;tail.sp=loop_sp_;tail.pc=out_.loop_end;
            for(auto p=ins_.find(out_.loop_end);p!=ins_.find(out_.end);++p){if(p==ins_.end()||p->second.in.mnemonic!=ZYDIS_MNEMONIC_POP||!Full(p->second.op[0])||unsigned(Reg(p->second.op[0].reg.value))!=out_.source_register||!Normal(tail,p->second))return {};}
            if(tail.sp!=scope_sp_)return {};
            for(auto p=ins_.find(out_.end);p!=std::prev(ins_.end());++p){if(p==ins_.end())return {};const auto m=p->second.in.mnemonic;if(m!=ZYDIS_MNEMONIC_POP&&m!=ZYDIS_MNEMONIC_ADD)return {};if(!Normal(tail,p->second,true))return {};}
            if(tail.sp!=0||!have_frame_||out_.source_reads.empty()||out_.schedules.empty())return {};
        }
        const int64_t source_word=int64_t(scope_sp_)+out_.source_word_from_scope_stack;
        if(!out_.source_from_register)for(auto[a,n]:stack_writes_)if(a<source_word+4&&source_word<a+int64_t(n))return {};
        auto unique=[](auto&v){std::sort(v.begin(),v.end(),[](const auto&a,const auto&b){return std::tie(a.offset,a.bytes,a.alignment)<std::tie(b.offset,b.bytes,b.alignment);});v.erase(std::unique(v.begin(),v.end()),v.end());};
        unique(out_.source_reads);std::sort(out_.globals.begin(),out_.globals.end(),[](auto a,auto b){return std::tie(a.address,a.bytes,a.alignment)<std::tie(b.address,b.bytes,b.alignment);});out_.globals.erase(std::unique(out_.globals.begin(),out_.globals.end()),out_.globals.end());
        if(out_.source_reads.size()>kPrimitiveMaxFields||out_.globals.size()>kPrimitiveMaxGlobals||out_.schedules.size()>kPrimitiveMaxSchedules)return {};
        if(multiple_sources_){
            size_t fields=0;unsigned advancing=0;
            for(unsigned r:{3u,5u,6u,7u}){
                auto reads=source_reads_[r];unique(reads);
                if(reads.empty()){if(source_strides_[r])return {};continue;}
                int64_t first=INT64_MAX,last=INT64_MIN;
                for(auto f:reads){first=std::min(first,int64_t(f.offset));last=std::max(last,int64_t(f.offset)+f.bytes);}
                if(first<-4096||first>4096||last<=first||last-first>4096||(source_strides_[r]&&last-first>source_strides_[r]))return {};
                for(auto&f:reads)f.offset-=int32_t(first);
                fields+=reads.size();advancing+=source_strides_[r]!=0;
                out_.sources.push_back({r,source_strides_[r],int32_t(first),std::move(reads)});
            }
            if(out_.sources.size()<2||out_.sources.size()>kPrimitiveMaxSources||!advancing||fields>kPrimitiveMaxFields)return {};
            out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);return out_;
        }
        if(out_.source_from_register){
            int64_t first=INT64_MAX,last=INT64_MIN;
            for(auto read:out_.source_reads){first=std::min(first,int64_t(read.offset));last=std::max(last,int64_t(read.offset)+read.bytes);}
            if(first<-4096||first>4096||last-first>out_.stride)return {};
            out_.source_register_bias=int32_t(first);
            for(auto&read:out_.source_reads)read.offset-=int32_t(first);
        }
        out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);return out_;
    }
public:
    std::optional<PrimitiveLoopEffects>Run(std::span<const uint8_t>code,uint32_t base,uint32_t begin_api,uint32_t end_api,std::span<const PrimitiveWriterTarget>writers){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!begin_api||!end_api||begin_api==end_api||writers.empty())return {};
        std::set<uint32_t>targets;for(auto writer:writers)if(!writer.entry||writer.entry==begin_api||writer.entry==end_api||unsigned(writer.kind)>=4||!targets.insert(writer.entry).second)return {};
        writers_=writers;out_.entry=base;ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
        uint32_t begin_call=0,back=0,loop=0;
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
                i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Immediate(i)||i.in.length!=5)return {};const auto to=Target(i);
                if(to==begin_api){if(begin_call)return {};begin_call=i.at;}
                else if(std::none_of(writers.begin(),writers.end(),[&](auto w){return w.entry==to;}))return {};
            }
            if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){if(!Immediate(i))return {};auto to=Target(i);
                if(i.at+i.in.length==base+code.size()){if(i.in.mnemonic!=ZYDIS_MNEMONIC_JMP||to!=end_api)return {};}
                else if(to<i.at){if(back||i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ||to<base)return {};back=i.at;loop=to;}
                else if(to>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!begin_call||!back||loop<=begin_call||!ins_.count(loop)||ins_.rbegin()->second.in.mnemonic!=ZYDIS_MNEMONIC_JMP||Target(ins_.rbegin()->second)!=end_api)return {};
        for(const auto&[at,i]:ins_)if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){if(at==ins_.rbegin()->first)continue;if(!ins_.count(Target(i)))return {};}
        auto latch=ins_.find(back);if(latch==ins_.begin())return {};const auto&dec=(--latch)->second;
        if(dec.in.mnemonic!=ZYDIS_MNEMONIC_DEC||!Full(dec.op[0]))return {};out_.counter_register=Reg(dec.op[0].reg.value);
        if(!Saved(out_.counter_register)||latch==ins_.begin())return {};const auto&advance=(--latch)->second;
        if(advance.in.mnemonic!=ZYDIS_MNEMONIC_ADD||!Full(advance.op[0])||advance.op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)return {};
        out_.source_register=Reg(advance.op[0].reg.value);out_.stride=uint32_t(advance.op[1].imm.value.u);
        if(!Saved(out_.source_register)||out_.source_register==out_.counter_register||out_.stride<4||out_.stride>4096||(out_.stride&3))return {};
        out_.loop_begin=loop;out_.loop_end=back+ins_.at(back).in.length;latch_=back;
        State prefix{};for(int n=0;n<8;++n)prefix.regs[n]={Value::Entry,n};prefix.regs[4]={};bool began=false,guarded=false,source=false;uint32_t guard_target=0;Value scope_count;
        for(auto p=ins_.begin();p!=ins_.find(loop);++p){auto&i=p->second;
            if(i.at==begin_call){if(began)return {};auto arg=prefix.stack.find(prefix.sp);if(arg==prefix.stack.end()||arg->second.kind!=Value::Constant||arg->second.value<1||arg->second.value>10)return {};
                out_.primitive=arg->second.value;prefix.sp+=4;for(int n:{0,1,2})prefix.regs[n]={};scope_sp_=prefix.sp;out_.begin=i.at+i.in.length;began=true;scope_count=prefix.regs[out_.counter_register];continue;}
            if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){
                if(!began||guarded||(i.in.mnemonic!=ZYDIS_MNEMONIC_JZ&&i.in.mnemonic!=ZYDIS_MNEMONIC_JBE)||p==ins_.begin())return {};
                auto previous=std::prev(p);const auto&t=previous->second;
                if(t.in.mnemonic!=ZYDIS_MNEMONIC_TEST||!Full(t.op[0])||!Full(t.op[1])||t.op[0].reg.value!=t.op[1].reg.value||unsigned(Reg(t.op[0].reg.value))!=out_.counter_register||prefix.regs[out_.counter_register]!=scope_count)return {};
                guard_target=Target(i);if(guard_target<out_.loop_end)return {};out_.end=guard_target;guarded=true;continue;
            }
            if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL||i.in.mnemonic==ZYDIS_MNEMONIC_JMP)return {};
            if(began&&i.in.mnemonic==ZYDIS_MNEMONIC_MOV&&Full(i.op[0])&&unsigned(Reg(i.op[0].reg.value))==out_.source_register&&i.op[1].type==ZYDIS_OPERAND_TYPE_MEMORY){
                if(source||!guarded||i.op[1].size!=32||i.op[1].mem.base!=ZYDIS_REGISTER_ESP||i.op[1].mem.index!=ZYDIS_REGISTER_NONE||i.op[1].mem.segment!=ZYDIS_REGISTER_SS)return {};
                const int64_t entry_word=prefix.sp+i.op[1].mem.disp.value;if(entry_word<4||entry_word>64||(entry_word&3))return {};
                out_.source_word_from_scope_stack=int32_t(entry_word-scope_sp_);if(!Frame(entry_word,4))return {};
                prefix.regs[out_.source_register]={Value::Source,0};source=true;continue;
            }
            if(!Normal(prefix,i,!began))return {};
            if(began&&i.in.mnemonic==ZYDIS_MNEMONIC_PUSH&&!Frame(prefix.sp,4,true))return {};
        }
        if(!began||!guarded||!source||prefix.regs[out_.counter_register].kind!=Value::Entry||prefix.regs[out_.counter_register]!=scope_count||!Saved(out_.counter_register))return {};
        out_.input_count_register=prefix.regs[out_.counter_register].value;
        if(out_.input_count_register==4||prefix.regs[out_.source_register].kind!=Value::Source)return {};
        source_bias_=prefix.regs[out_.source_register].value;if(source_bias_<0||source_bias_>=out_.stride)return {};
        loop_sp_=prefix.sp;prefix.pc=loop;prefix.regs[out_.counter_register]={Value::Count,0};
        return AnalyzeBody(prefix,back);
    }
    // Bounded non-empty counted body. Setup and final End stay outside ownership.
    // Registers are snapshotted at entry; no calling convention is assumed for
    // opaque setup calls that executed before this region.
    std::optional<PrimitiveLoopEffects>RunRegister(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!end_api||primitive<1||primitive>10||writers.empty())return {};
        std::set<uint32_t>targets;for(auto writer:writers)if(!writer.entry||writer.entry==end_api||unsigned(writer.kind)>=4||!targets.insert(writer.entry).second)return {};
        writers_=writers;out_.entry=out_.begin=base;out_.primitive=primitive;out_.source_from_register=true;
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);uint32_t back=0;
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
               i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            const bool terminal=n+i.in.length==code.size();
            if(terminal){if((i.in.mnemonic!=ZYDIS_MNEMONIC_CALL&&i.in.mnemonic!=ZYDIS_MNEMONIC_JMP)||!Immediate(i)||i.in.length!=5||Target(i)!=end_api)return {};out_.end=i.at;}
            else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Immediate(i)||i.in.length!=5||std::none_of(writers.begin(),writers.end(),[&](auto w){return w.entry==Target(i);}))return {};}
            else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(!Immediate(i))return {};const auto to=Target(i);if(to<i.at){if(back||i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ||to!=base)return {};back=i.at;}
                else if(to>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!back||!out_.end||back+ins_.at(back).in.length!=out_.end)return {};
        for(const auto&[at,i]:ins_)if(at!=out_.end&&(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP)&&!ins_.count(Target(i)))return {};
        auto latch=ins_.find(back);if(latch==ins_.begin())return {};const auto&dec=(--latch)->second;
        if(dec.in.mnemonic!=ZYDIS_MNEMONIC_DEC||!Full(dec.op[0]))return {};out_.counter_register=Reg(dec.op[0].reg.value);
        if(!Saved(out_.counter_register)||latch==ins_.begin())return {};const auto&advance=(--latch)->second;
        if(advance.in.mnemonic!=ZYDIS_MNEMONIC_ADD||!Full(advance.op[0])||advance.op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)return {};
        out_.source_register=Reg(advance.op[0].reg.value);out_.stride=uint32_t(advance.op[1].imm.value.u);
        if(!Saved(out_.source_register)||out_.source_register==out_.counter_register||out_.stride<4||out_.stride>4096||(out_.stride&3))return {};
        out_.input_count_register=out_.counter_register;out_.loop_begin=base;out_.loop_end=out_.end;latch_=back;
        State prefix{};prefix.pc=base;prefix.regs[out_.source_register]={Value::Source,0};prefix.regs[out_.counter_register]={Value::Count,0};
        return AnalyzeBody(prefix,back);
    }

    // Counted body with a frame-local decrement,after opaque setup has run.
    // Prove the complete load/advance/decrement/store latch;never infer a root
    // from a nearby stack word. Saved-register tail remains original/unowned.
    std::optional<PrimitiveLoopEffects>RunStackCounted(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers,bool multiple=false){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!end_api||primitive<1||primitive>10||writers.empty())return {};
        std::set<uint32_t>targets;for(auto w:writers)if(!w.entry||w.entry==end_api||unsigned(w.kind)>=4||!targets.insert(w.entry).second)return {};
        multiple_sources_=multiple;out_.source_register=UINT32_MAX;
        writers_=writers;out_.entry=out_.begin=out_.loop_begin=base;out_.primitive=primitive;out_.source_from_register=true;out_.stack_count=true;
        out_.counter_register=out_.input_count_register=UINT32_MAX;
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);uint32_t back=0,terminal=0;
        if(multiple){
            Instruction first{};first.at=base;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data(),code.size(),&first.in,first.op.data())))return {};
            if(first.in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(!Immediate(first)||Target(first)<=base||Target(first)-base>32)return {};
                out_.loop_begin=Target(first);
            }
        }
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
               i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(n+i.in.length==code.size()){
                if((i.in.mnemonic!=ZYDIS_MNEMONIC_CALL&&i.in.mnemonic!=ZYDIS_MNEMONIC_JMP)||!Immediate(i)||i.in.length!=5||Target(i)!=end_api)return {};terminal=i.at;
            }else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Immediate(i)||i.in.length!=5||std::none_of(writers.begin(),writers.end(),[&](auto w){return w.entry==Target(i);}))return {};}
            else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(!Immediate(i))return {};const auto to=Target(i);if(to<i.at){if(back||i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ||to!=out_.loop_begin)return {};back=i.at;}
                else if(to>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!back||!terminal)return {};
        if(out_.loop_begin!=base){
            auto it=std::next(ins_.begin());
            for(;it!=ins_.end()&&it->first<out_.loop_begin;++it)if(!AlignmentNop(it->second))return {};
            if(it==ins_.end()||it->first!=out_.loop_begin)return {};
        }
        out_.end=out_.loop_end=back+ins_.at(back).in.length;latch_=back;
        for(const auto&[at,i]:ins_)if(at!=terminal&&(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP)){
            const auto to=Target(i);if(!ins_.count(to)||(at!=back&&to>=out_.end))return {};
        }
        auto store=ins_.find(back);if(std::distance(ins_.begin(),store)<4)return {};--store;
        auto dec=std::prev(store),load=std::prev(dec);
        auto stack_word=[](const ZydisDecodedOperand&o){return o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32&&o.mem.base==ZYDIS_REGISTER_ESP&&o.mem.index==ZYDIS_REGISTER_NONE&&o.mem.segment==ZYDIS_REGISTER_SS;};
        if(store->second.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!stack_word(store->second.op[0])||!Full(store->second.op[1])||
           dec->second.in.mnemonic!=ZYDIS_MNEMONIC_DEC||!Full(dec->second.op[0])||dec->second.op[0].reg.value!=store->second.op[1].reg.value)return {};
        unsigned advancing=0;
        do{
            const auto&i=load->second;
            if(i.in.mnemonic!=ZYDIS_MNEMONIC_ADD||!Full(i.op[0])||i.op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||!Saved(Reg(i.op[0].reg.value)))break;
            const unsigned reg=unsigned(Reg(i.op[0].reg.value));const uint32_t stride=uint32_t(i.op[1].imm.value.u);
            if(source_strides_[reg]||stride<4||stride>4096||(stride&3)||++advancing>kPrimitiveMaxSources)return {};
            source_strides_[reg]=stride;
            if(!multiple){out_.source_register=reg;out_.stride=stride;}
            if(load==ins_.begin())return {};--load;
        }while(multiple);
        if(!advancing||load->second.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!Full(load->second.op[0])||load->second.op[0].reg.value!=dec->second.op[0].reg.value||!stack_word(load->second.op[1])||
           load->second.op[1].mem.disp.value!=store->second.op[0].mem.disp.value)return {};
        const auto count_reg=Reg(load->second.op[0].reg.value);if(count_reg<0||count_reg>2)return {};
        const int64_t word=load->second.op[1].mem.disp.value;if(word<-4096||word>4096||(word&3))return {};
        out_.count_word_from_scope_stack=int32_t(word);
        unsigned pops=0;for(auto it=ins_.find(out_.end);it!=ins_.find(terminal);++it){
            if(it==ins_.end()||it->second.in.mnemonic!=ZYDIS_MNEMONIC_POP||!Full(it->second.op[0])||!Saved(Reg(it->second.op[0].reg.value))||++pops>4)return {};
        }
        State prefix{};prefix.pc=base;prefix.stack[out_.count_word_from_scope_stack]={Value::Count,0};
        if(multiple)for(unsigned r:{3u,5u,6u,7u})prefix.regs[r]={Value::Source,0,r};
        else prefix.regs[out_.source_register]={Value::Source,0};
        if(!Frame(word,4))return {};
        return AnalyzeBody(prefix,back);
    }

    // A guarded countdown with independently advancing roots. The prefix is
    // checked but remains original; ownership starts at the nonempty body.
    std::optional<PrimitiveLoopEffects>RunWitnessed(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!end_api||primitive<1||primitive>10||writers.empty())return {};
        std::set<uint32_t>targets;for(auto w:writers)if(!w.entry||w.entry==end_api||unsigned(w.kind)>=4||!targets.insert(w.entry).second)return {};
        witnessed_sources_=multiple_sources_=true;root_words_.fill(INT32_MIN);root_reads_guarded_.fill(true);writers_=writers;
        out_.entry=base;out_.primitive=primitive;out_.source_from_register=out_.witnessed_sources=true;out_.source_register=out_.input_count_register=UINT32_MAX;
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);uint32_t back=0,loop=0,terminal=0;
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
                i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(n+i.in.length==code.size()){
                if((i.in.mnemonic!=ZYDIS_MNEMONIC_CALL&&i.in.mnemonic!=ZYDIS_MNEMONIC_JMP)||!Immediate(i)||i.in.length!=5||Target(i)!=end_api)return {};terminal=i.at;
            }else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Immediate(i)||i.in.length!=5||!targets.count(Target(i)))return {};}
            else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(!Immediate(i))return {};const auto to=Target(i);
                if(to<i.at){if(back||i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ||to<=base)return {};back=i.at;loop=to;}
                else if(to>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!back||!terminal||back+ins_.at(back).in.length!=terminal||!ins_.count(loop)||ins_.size()<7)return {};
        auto stack_word=[](const ZydisDecodedOperand&o){return o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32&&o.mem.base==ZYDIS_REGISTER_ESP&&
            o.mem.index==ZYDIS_REGISTER_NONE&&o.mem.segment==ZYDIS_REGISTER_SS&&o.mem.disp.value>=0&&o.mem.disp.value<=4096&&!(o.mem.disp.value&3);};
        auto p=ins_.begin();const auto&load=(p++)->second;const auto&test=(p++)->second;const auto&skip=(p++)->second;const auto&copy=(p++)->second;
        if(load.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!Full(load.op[0])||Reg(load.op[0].reg.value)>2||!stack_word(load.op[1])||
            test.in.mnemonic!=ZYDIS_MNEMONIC_TEST||!Full(test.op[0])||!Full(test.op[1])||test.op[0].reg.value!=load.op[0].reg.value||test.op[1].reg.value!=load.op[0].reg.value||
            skip.in.mnemonic!=ZYDIS_MNEMONIC_JLE||Target(skip)!=terminal||copy.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!Full(copy.op[0])||!Full(copy.op[1])||
            !Saved(Reg(copy.op[0].reg.value))||copy.op[1].reg.value!=load.op[0].reg.value)return {};
        for(;p!=ins_.end()&&p->first<loop;++p)if(!AlignmentNop(p->second))return {};
        if(p==ins_.end()||p->first!=loop)return {};
        out_.counter_register=unsigned(Reg(copy.op[0].reg.value));out_.count_word_from_scope_stack=int32_t(load.op[1].mem.disp.value);
        out_.begin=out_.loop_begin=loop;out_.end=out_.loop_end=terminal;
        // Only flag-preserving tail instructions may separate DEC and JNZ.
        auto dec=ins_.find(back);bool have_dec=false;
        for(unsigned n=0;dec!=ins_.find(loop)&&n<8;++n){--dec;const auto&i=dec->second;
            if(i.in.mnemonic==ZYDIS_MNEMONIC_DEC){have_dec=Full(i.op[0])&&unsigned(Reg(i.op[0].reg.value))==out_.counter_register;break;}
            if(i.in.mnemonic!=ZYDIS_MNEMONIC_MOV&&i.in.mnemonic!=ZYDIS_MNEMONIC_LEA&&!AlignmentNop(i))return {};
        }
        if(!have_dec)return {};
        for(const auto&[at,i]:ins_)if(at>=loop&&at<terminal&&(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP)){
            const auto to=Target(i);if(!ins_.count(to)||(at!=back&&(to<=at||to>=back)))return {};
        }
        State initial{};initial.pc=loop;initial.stack[out_.count_word_from_scope_stack]={Value::Count,0};
        for(unsigned r:{3u,5u,6u,7u})initial.regs[r]=r==out_.counter_register?Value{Value::Count,0}:Value{Value::Source,0,r};
        if(!Frame(out_.count_word_from_scope_stack,4))return {};
        std::vector<State>todo{initial},paths;unsigned work=0;
        while(!todo.empty()){
            State state=std::move(todo.back());todo.pop_back();
            for(;;){
                if(++work>16384||++state.steps>512)return {};auto found=ins_.find(state.pc);if(found==ins_.end())return {};const auto&i=found->second;const auto next=i.at+i.in.length;
                if(i.at==back){
                    if(state.sp||state.regs[out_.counter_register]!=Value{Value::Count,-1}||state.stack[out_.count_word_from_scope_stack]!=Value{Value::Count,0}||
                        state.calls.empty()||state.calls.back().slot!=0||std::count_if(state.calls.begin(),state.calls.end(),[](const auto&c){return c.slot==0;})!=1||paths.size()>=32)return {};
                    paths.push_back(std::move(state));break;
                }
                if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Writer(state,i))return {};state.test_pc=0;}
                else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){
                    const auto to=Target(i);if(to<=i.at||to>=back||todo.size()>=32||found==ins_.begin())return {};
                    const auto&t=std::prev(found)->second;auto branch=state;branch.pc=to;
                    bool presence=false;Value value{};
                    if(state.test_pc==t.at&&t.in.mnemonic==ZYDIS_MNEMONIC_TEST&&Full(t.op[0])&&Full(t.op[1])&&t.op[0].reg.value==t.op[1].reg.value){
                        value=state.regs[Reg(t.op[0].reg.value)];presence=value.kind==Value::Source;
                    }
                    branch.test_pc=state.test_pc=0;
                    if(presence){
                        if(i.in.mnemonic!=ZYDIS_MNEMONIC_JZ||value.value||value.root>=8)return {};const uint32_t bit=1u<<value.root;
                        auto assume=[&](State&s,bool nonzero){if((s.presence_known&bit)&&bool(s.presence_nonzero&bit)!=nonzero)return false;
                            s.presence_known|=bit;if(nonzero)s.presence_nonzero|=bit;else s.presence_nonzero&=~bit;return true;};
                        if(assume(branch,false))todo.push_back(std::move(branch));if(!assume(state,true))break;
                    }else{todo.push_back(std::move(branch));}
                }else if(i.in.mnemonic==ZYDIS_MNEMONIC_JMP){state.pc=Target(i);continue;}
                else{state.test_pc=i.in.mnemonic==ZYDIS_MNEMONIC_TEST?i.at:0;if(!Normal(state,i))return {};}
                state.pc=next;
            }
        }
        if(paths.empty()||!have_frame_)return {};
        auto origin=[&](const auto&s,unsigned root)->Value{
            if(root_words_[root]==INT32_MIN)return s.regs[root];
            const auto word=root_words_[root];auto it=s.stack.find(word);if(it!=s.stack.end())return it->second;
            return s.poisoned_words.count(word)?Value{}:Value{Value::Source,0,root};
        };
        std::vector<unsigned>roots;size_t fields=0;unsigned advancing=0;
        for(unsigned root=0;root<8;++root){auto reads=source_reads_[root];if(reads.empty())continue;
            std::sort(reads.begin(),reads.end(),[](auto a,auto b){return std::tie(a.offset,a.bytes,a.alignment)<std::tie(b.offset,b.bytes,b.alignment);});reads.erase(std::unique(reads.begin(),reads.end()),reads.end());
            if(roots.size()>=kPrimitiveMaxWitnessSources||fields+reads.size()>kPrimitiveMaxFields)return {};fields+=reads.size();
            bool nullable=false;for(const auto&s:paths)nullable|=(s.presence_known&(1u<<root))&&!(s.presence_nonzero&(1u<<root));
            if(nullable&&!root_reads_guarded_[root])return {};int64_t stride=-1;
            for(const auto&s:paths){if(nullable&&!(s.presence_known&(1u<<root)))return {};
                const bool active=!nullable||bool(s.presence_nonzero&(1u<<root));const auto end=origin(s,root);
                if(end.kind!=Value::Source||end.root!=root)return {};
                if(!active){if(end.value)return {};continue;}
                if(end.value<0||end.value>4096||(end.value&3)||(stride>=0&&stride!=end.value))return {};stride=end.value;
            }
            if(stride<0)return {};advancing+=stride!=0;const bool frame=root_words_[root]!=INT32_MIN;const int32_t bias=frame?0:reads.front().offset;
            if(bias<-4096||bias>4096||(nullable&&bias))return {};
            for(auto&read:reads){read.offset-=bias;if(read.offset<0||uint64_t(read.offset)+read.bytes>uint64_t(stride?stride:4096)||stride%read.alignment)return {};}
            out_.sources.push_back({frame?UINT32_MAX:root,uint32_t(stride),bias,std::move(reads),frame,nullable,frame?root_words_[root]:0,0,nullable});roots.push_back(root);
        }
        if(roots.size()<2||!advancing)return {};
        for(auto[at,n]:stack_writes_)if(at<int64_t(out_.count_word_from_scope_stack)+4&&out_.count_word_from_scope_stack<at+int64_t(n))return {};
        for(auto&path:paths){uint32_t mask=0;if(path.witnesses.size()!=path.calls.size())return {};
            for(size_t k=0;k<roots.size();++k)if(!out_.sources[k].nullable||(path.presence_nonzero&(1u<<roots[k])))mask|=1u<<k;
            for(size_t c=0;c<path.calls.size();++c){auto&call=path.calls[c];const auto&snapshot=path.witnesses[c];
                const unsigned kind=unsigned(call.kind),saved=kind==3?8:4;constexpr uint32_t args[]={12,20,20,8};
                const int64_t write_lo=int64_t(call.callee_stack)-saved-4,write_hi=int64_t(call.callee_stack)+4;
                auto safe_word=[&](int32_t word){return word>=low_&&int64_t(word)+4<=high_&&!(word&3)&&!(word<write_hi&&write_lo<int64_t(word)+4);};
                // All original frame roots survive the writer's entire ABI area.
                for(auto root:roots)if(root_words_[root]!=INT32_MIN){const auto word=root_words_[root];
                    if(word<write_lo+args[kind]+4+saved+4&&write_lo<int64_t(word)+4)return {};
                }
                for(size_t k=0;k<roots.size();++k){const unsigned root=roots[k];bool found=false;
                    auto accept=[&](Value value,unsigned reg,int32_t word){if(found||value.kind!=Value::Source||value.root!=root||value.value<-4096||value.value>4096||
                            (!(mask&(1u<<k))&&value.value))return;
                        call.roots.push_back({unsigned(k),reg,word,int32_t(value.value)});found=true;};
                    const auto value=origin(snapshot,root);
                    if(root_words_[root]!=INT32_MIN){if(safe_word(root_words_[root]))accept(value,UINT32_MAX,root_words_[root]);}
                    else accept(value,root,0);
                    for(unsigned reg:{3u,5u,6u,7u})if(reg!=out_.counter_register)accept(snapshot.regs[reg],reg,0);
                    for(auto[word,v]:snapshot.stack)if(safe_word(word))accept(v,UINT32_MAX,word);
                    if(!found)return {};
                }
            }
            bool duplicate=false;for(size_t i=0;i<out_.schedules.size();++i)if(out_.schedules[i]==path.calls&&out_.schedule_source_masks[i]==mask)duplicate=true;
            if(!duplicate){out_.schedules.push_back(std::move(path.calls));out_.schedule_source_masks.push_back(mask);}
        }
        if(out_.schedules.empty()||out_.schedules.size()>kPrimitiveMaxWitnessSchedules)return {};
        std::sort(out_.globals.begin(),out_.globals.end(),[](auto a,auto b){return std::tie(a.address,a.bytes,a.alignment)<std::tie(b.address,b.bytes,b.alignment);});
        out_.globals.erase(std::unique(out_.globals.begin(),out_.globals.end()),out_.globals.end());if(out_.globals.size()>kPrimitiveMaxGlobals)return {};
        out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);return out_;
    }

    // Nonempty body: one saved index increases toward an immutable frame
    // limit. Nullable frame guards govern the same per-iteration read/call path.
    std::optional<PrimitiveLoopEffects>RunIndexed(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!end_api||primitive<1||primitive>10||writers.empty())return {};
        std::set<uint32_t>targets;for(auto w:writers)if(!w.entry||w.entry==end_api||unsigned(w.kind)>=4||!targets.insert(w.entry).second)return {};
        indexed_sources_=multiple_sources_=true;root_words_.fill(INT32_MIN);root_guards_.fill(INT32_MIN);
        writers_=writers;out_.entry=out_.begin=out_.loop_begin=base;out_.primitive=primitive;
        out_.source_from_register=out_.stack_count=out_.indexed_count=true;out_.source_register=out_.input_count_register=UINT32_MAX;
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);uint32_t back=0,terminal=0;
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
               i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(n+i.in.length==code.size()){
                if((i.in.mnemonic!=ZYDIS_MNEMONIC_CALL&&i.in.mnemonic!=ZYDIS_MNEMONIC_JMP)||!Immediate(i)||i.in.length!=5||Target(i)!=end_api)return {};terminal=i.at;
            }else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Immediate(i)||i.in.length!=5||std::none_of(writers.begin(),writers.end(),[&](auto w){return w.entry==Target(i);}))return {};}
            else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(!Immediate(i))return {};const auto to=Target(i);
                if(to<i.at){if(back||i.in.mnemonic!=ZYDIS_MNEMONIC_JL||to!=base)return {};back=i.at;}
                else if(to>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!back||!terminal||back+ins_.at(back).in.length!=terminal)return {};
        auto cmp=std::prev(ins_.find(back));if(cmp->second.in.mnemonic!=ZYDIS_MNEMONIC_CMP||!Full(cmp->second.op[0])||!Full(cmp->second.op[1]))return {};
        const unsigned index=unsigned(Reg(cmp->second.op[0].reg.value));const auto limit_reg=Reg(cmp->second.op[1].reg.value);
        if(!Saved(int(index))||limit_reg<0||limit_reg>2)return {};out_.counter_register=index;
        auto at=cmp;unsigned advancing=0;
        while(at!=ins_.begin()){
            auto prior=std::prev(at);const auto&i=prior->second;
            if(i.in.mnemonic!=ZYDIS_MNEMONIC_ADD||!Full(i.op[0])||i.op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)break;
            const auto reg=Reg(i.op[0].reg.value);const auto stride=i.op[1].imm.value.u;
            if(!Saved(reg)||unsigned(reg)==index||source_strides_[reg]||stride<4||stride>4096||(stride&3)||++advancing>kPrimitiveMaxSources)return {};
            source_strides_[reg]=uint32_t(stride);at=prior;
        }
        if(!advancing||at==ins_.begin())return {};auto inc=std::prev(at);
        if(inc->second.in.mnemonic!=ZYDIS_MNEMONIC_INC||!Full(inc->second.op[0])||unsigned(Reg(inc->second.op[0].reg.value))!=index||inc==ins_.begin())return {};
        auto load=std::prev(inc);const auto&li=load->second;const auto&word=li.op[1];
        if(li.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!Full(li.op[0])||Reg(li.op[0].reg.value)!=limit_reg||word.type!=ZYDIS_OPERAND_TYPE_MEMORY||word.size!=32||
            word.mem.base!=ZYDIS_REGISTER_ESP||word.mem.index!=ZYDIS_REGISTER_NONE||word.mem.segment!=ZYDIS_REGISTER_SS||word.mem.disp.value<0||word.mem.disp.value>4096||(word.mem.disp.value&3))return {};
        out_.count_word_from_scope_stack=int32_t(word.mem.disp.value);out_.end=out_.loop_end=terminal;
        State prefix{};prefix.pc=base;prefix.stack[out_.count_word_from_scope_stack]={Value::Count,0};
        for(unsigned r:{3u,5u,6u,7u})prefix.regs[r]=r==index?Value{Value::Index,0,r}:Value{Value::Source,0,r};
        if(!Frame(out_.count_word_from_scope_stack,4))return {};
        std::vector<State>todo{prefix},paths;unsigned work=0;
        while(!todo.empty()){
            State state=std::move(todo.back());todo.pop_back();
            for(;;){if(++work>16384||++state.steps>512)return {};auto found=ins_.find(state.pc);if(found==ins_.end())return {};const auto&i=found->second;const auto next=i.at+i.in.length;
                while(!state.guard_ends.empty()&&i.at>=state.guard_ends.back().first)state.guard_ends.pop_back();
                if(i.at==back){
                    auto count=state.stack.find(out_.count_word_from_scope_stack);
                    if(state.sp||state.regs[index]!=Value{Value::Index,1,index}||state.regs[limit_reg]!=Value{Value::Count,0}||count==state.stack.end()||count->second!=Value{Value::Count,0})return {};
                    for(unsigned r:{3u,5u,6u,7u})if(r!=index&&state.regs[r]!=Value{Value::Source,source_strides_[r],r})return {};
                    if(state.calls.empty()||state.calls.size()>kPrimitiveMaxCalls||state.calls.back().slot!=0||std::count_if(state.calls.begin(),state.calls.end(),[](auto c){return c.slot==0;})!=1||paths.size()>=32)return {};
                    paths.push_back(std::move(state));break;
                }
                if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){
                    if(state.regs[index]!=Value{Value::Index,0,index}||!Writer(state,i))return {};state.test_pc=0;
                }else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){
                    const auto to=Target(i);if(to<=i.at||to>=back||todo.size()>=32||(i.in.mnemonic!=ZYDIS_MNEMONIC_JZ&&i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ)||found==ins_.begin())return {};
                    const auto&test=std::prev(found)->second;
                    if(state.test_pc!=test.at||test.in.mnemonic!=ZYDIS_MNEMONIC_TEST||!Full(test.op[0])||!Full(test.op[1])||test.op[0].reg.value!=test.op[1].reg.value)return {};
                    const auto value=state.regs[Reg(test.op[0].reg.value)];if(value.kind!=Value::Source||value.value||value.root>=8||root_words_[value.root]==INT32_MIN)return {};
                    const uint32_t bit=1u<<value.root;const bool jumps_nonzero=i.in.mnemonic==ZYDIS_MNEMONIC_JNZ;auto branch=state;branch.pc=to;branch.test_pc=state.test_pc=0;
                    auto assume=[&](State&v,bool nonzero){if((v.presence_known&bit)&&bool(v.presence_nonzero&bit)!=nonzero)return false;v.presence_known|=bit;if(nonzero)v.presence_nonzero|=bit;else v.presence_nonzero&=~bit;return true;};
                    // The guarded forward body is entered only on nonzero.
                    // A JNZ that skips a nonzero body would require a separate
                    // dominance proof; do not infer it from nearby pointer use.
                    if(jumps_nonzero)return {};
                    if(assume(branch,false))todo.push_back(std::move(branch));
                    if(!assume(state,true))break;state.guard_ends.push_back({to,value.root});
                }else if(i.in.mnemonic==ZYDIS_MNEMONIC_JMP){return {};
                }else{state.test_pc=i.in.mnemonic==ZYDIS_MNEMONIC_TEST?i.at:0;if(!Normal(state,i))return {};}
                state.pc=next;
            }
        }
        if(paths.empty()||!have_frame_||!out_.globals.empty())return {};
        std::vector<unsigned>roots;size_t fields=0;
        for(unsigned root=0;root<8;++root){auto reads=source_reads_[root];
            std::sort(reads.begin(),reads.end(),[](auto a,auto b){return std::tie(a.offset,a.bytes,a.alignment)<std::tie(b.offset,b.bytes,b.alignment);});reads.erase(std::unique(reads.begin(),reads.end()),reads.end());
            if(reads.empty()){if(Saved(int(root))&&source_strides_[root])return {};continue;}
            if(roots.size()>=kPrimitiveMaxSources||fields+reads.size()>kPrimitiveMaxFields||root_guards_[root]==INT32_MIN)return {};fields+=reads.size();
            const bool stack_root=root_words_[root]!=INT32_MIN;const int32_t bias=stack_root?0:reads.front().offset;
            if(bias<-4096||bias>4096)return {};for(auto&read:reads){read.offset-=bias;if(read.offset<0||uint64_t(read.offset)+read.bytes>(source_strides_[root]?source_strides_[root]:4096))return {};}
            const bool nullable=root_guards_[root]!=INT32_MAX;
            if(stack_root&&nullable&&root_guards_[root]!=root_words_[root])return {};
            out_.sources.push_back({stack_root?UINT32_MAX:root,source_strides_[root],bias,std::move(reads),stack_root,nullable,stack_root?root_words_[root]:0,nullable?root_guards_[root]:0});roots.push_back(root);
        }
        if(roots.size()<2)return {};
        for(const auto&source:out_.sources)for(auto[at,n]:stack_writes_){
            auto overlaps=[&](int32_t word){return at<int64_t(word)+4&&word<at+int64_t(n);};
            if((source.stack_root&&overlaps(source.word_from_stack))||(source.nullable&&overlaps(source.presence_word_from_stack))||overlaps(out_.count_word_from_scope_stack))return {};
        }
        for(const auto&path:paths){uint32_t mask=0;
            for(size_t i=0;i<roots.size();++i){const auto&source=out_.sources[i];if(!source.nullable){mask|=1u<<i;continue;}
                unsigned guard=8;for(unsigned r=0;r<8;++r)if(root_words_[r]==source.presence_word_from_stack){guard=r;break;}
                if(guard==8||!(path.presence_known&(1u<<guard)))return {};if(path.presence_nonzero&(1u<<guard))mask|=1u<<i;
            }
            bool duplicate=false;for(size_t i=0;i<out_.schedules.size();++i)if(out_.schedules[i]==path.calls&&out_.schedule_source_masks[i]==mask)duplicate=true;
            if(!duplicate){out_.schedules.push_back(path.calls);out_.schedule_source_masks.push_back(mask);}
        }
        if(out_.schedules.empty()||out_.schedules.size()>kPrimitiveMaxSchedules)return {};
        out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);return out_;
    }

    // Fixed forward-only primitive. All original arithmetic remains emitted;
    // the proof owns only the known writers and their bounded memory effects.
    std::optional<PrimitiveLoopEffects>RunFixed(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||!end_api||primitive<1||primitive>10||writers.empty())return {};
        std::set<uint32_t>targets;for(auto writer:writers)if(!writer.entry||writer.entry==end_api||unsigned(writer.kind)>=4||!targets.insert(writer.entry).second)return {};
        writers_=writers;out_.entry=out_.begin=out_.loop_begin=base;out_.primitive=primitive;
        out_.counter_register=out_.source_register=out_.input_count_register=UINT32_MAX;
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);uint32_t last_writer_end=0,terminal=0;
        for(uint32_t n=0;n<code.size();){Instruction i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+n,code.size()-n,&i.in,i.op.data()))||i.in.address_width!=32||i.in.stack_width!=32||
               i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(n+i.in.length==code.size()){
                if((i.in.mnemonic!=ZYDIS_MNEMONIC_CALL&&i.in.mnemonic!=ZYDIS_MNEMONIC_JMP)||!Immediate(i)||i.in.length!=5||Target(i)!=end_api)return {};terminal=i.at;
            }else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){
                if(!Immediate(i)||i.in.length!=5||std::none_of(writers.begin(),writers.end(),[&](auto w){return w.entry==Target(i);}))return {};last_writer_end=i.at+i.in.length;
            }else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){if(!Immediate(i)||Target(i)<=i.at||Target(i)>=base+code.size())return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(!last_writer_end||!terminal||last_writer_end>terminal||!ins_.count(last_writer_end))return {};
        out_.end=out_.loop_end=last_writer_end;
        // Leave only a plain saved-register/stack epilogue outside ownership.
        for(auto p=ins_.find(last_writer_end);p->first<terminal;++p){const auto&i=p->second;
            if(i.in.mnemonic==ZYDIS_MNEMONIC_POP){if(!Full(i.op[0])||!Saved(Reg(i.op[0].reg.value)))return {};}
            else if(i.in.mnemonic!=ZYDIS_MNEMONIC_ADD||!Full(i.op[0])||i.op[0].reg.value!=ZYDIS_REGISTER_ESP||i.op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||i.op[1].imm.value.s<0||i.op[1].imm.value.u>65536)return {};
        }
        for(const auto&[at,i]:ins_)if(at<last_writer_end&&(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP))if(Target(i)>last_writer_end||!ins_.count(Target(i)))return {};
        State start{};start.pc=base;std::vector<State>todo{start};unsigned paths=0,work=0;
        while(!todo.empty()){
            State state=std::move(todo.back());todo.pop_back();
            for(;;){if(++work>16384||++state.steps>512)return {};
                if(state.pc==out_.end){
                    const auto count=uint32_t(std::count_if(state.calls.begin(),state.calls.end(),[](auto c){return c.slot==0;}));
                    if(state.sp||!count||state.calls.empty()||state.calls.back().slot!=0||(out_.fixed_vertices&&out_.fixed_vertices!=count))return {};
                    out_.fixed_vertices=count;if(std::find(out_.schedules.begin(),out_.schedules.end(),state.calls)==out_.schedules.end())out_.schedules.push_back(state.calls);
                    if(++paths>32)return {};break;
                }
                auto p=ins_.find(state.pc);if(p==ins_.end()||state.pc>out_.end)return {};const auto&i=p->second;const uint32_t next=i.at+i.in.length;
                if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){if(!Writer(state,i))return {};}
                else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){if(todo.size()>=32)return {};auto branch=state;branch.pc=Target(i);todo.push_back(std::move(branch));}
                else if(i.in.mnemonic==ZYDIS_MNEMONIC_JMP){state.pc=Target(i);continue;}
                else if(!Normal(state,i))return {};
                state.pc=next;
            }
        }
        if(!have_frame_||!out_.source_reads.empty()||out_.schedules.empty()||out_.schedules.size()>kPrimitiveMaxSchedules)return {};
        std::sort(out_.globals.begin(),out_.globals.end(),[](auto a,auto b){return std::tie(a.address,a.bytes,a.alignment)<std::tie(b.address,b.bytes,b.alignment);});
        out_.globals.erase(std::unique(out_.globals.begin(),out_.globals.end()),out_.globals.end());if(out_.globals.size()>kPrimitiveMaxGlobals)return {};
        out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);return out_;
    }

};
} // namespace primitive_loop_detail
// Every successful analyzer path uses Normal's explicit instruction whitelist
// and recognized Writer calls. FLDCW/LDMXCSR/FXRSTOR/opaque calls are excluded.
// FindPrimitiveLoopEffects separately rejects hooks, traces and foreign entries.
inline std::optional<PrimitiveLoopEffects>PrimitiveControlStable(std::optional<PrimitiveLoopEffects>r){
    if(r)r->stable_fp_control=true;return r;
}
inline std::optional<PrimitiveLoopEffects>AnalyzePrimitiveLoopEffects(std::span<const uint8_t>code,uint32_t base,uint32_t begin_api,uint32_t end_api,std::span<const PrimitiveWriterTarget>writers){
    return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.Run(code,base,begin_api,end_api,writers));
}
inline std::optional<PrimitiveLoopEffects>AnalyzeRegisterPrimitiveLoopEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
    return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunRegister(code,base,end_api,primitive,writers));
}
inline std::optional<PrimitiveLoopEffects>AnalyzeFixedPrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){
    return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunFixed(code,base,end_api,primitive,writers));
}
inline std::optional<PrimitiveLoopEffects>AnalyzeStackCountedPrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunStackCounted(code,base,end_api,primitive,writers));}
inline std::optional<PrimitiveLoopEffects>AnalyzeWitnessedPrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunWitnessed(code,base,end_api,primitive,writers));}
inline std::optional<PrimitiveLoopEffects>AnalyzeIndexedPrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunIndexed(code,base,end_api,primitive,writers));}
inline std::optional<PrimitiveLoopEffects>AnalyzeMultiSourcePrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t end_api,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers){return PrimitiveControlStable(primitive_loop_detail::Analyzer{}.RunStackCounted(code,base,end_api,primitive,writers,true));}
} // namespace temp_recomp
