// Offline abstract execution for bounded x86 leaf preparation helpers.
// Recognition is not binding, backing ownership, or permission to hold a lease.
#pragma once
#include <Zydis/Zydis.h>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>
namespace temp_recomp {
// Roots 0..7 are entry EAX,ECX,EDX,EBX,ESP,EBP,ESI,EDI. -1 is absolute;
// Optional roots8..11 are values of the four entry stack words at ESP+4..16.
// -2 is unknown. Stack-value roots must be bound at the call before projection.
// Root offsets require checked runtime address resolution.
struct LeafValue {int root=-2;int64_t offset=0;bool operator==(const LeafValue&)const=default;};
struct LeafAccess {
    uint32_t pc_offset;LeafValue address;uint32_t bytes;bool read,write;uint32_t alignment=1;
    bool operator==(const LeafAccess&)const=default;
};
struct BoundedLeafEffects {
    std::vector<LeafAccess> accesses;
    std::vector<uint32_t> instruction_offsets;
    std::array<LeafValue,8> output_registers;
    bool uses_sse_arithmetic=false;
    // Only the explicit forward-branch API enables x87 analysis. The original
    // arithmetic remains intact; callers must still check FPU state/exceptions.
    bool uses_x87_arithmetic=false;
    bool conditional_path=false; // One branch arm cannot be composed as an unconditional helper.
    uint32_t x87_peak_depth=0;
    uint32_t return_pop_bytes=0; // exact immediate decoded at the terminating RET
    // Proof obligations: cross-root stores must not alias another root's
    // accesses (including saved stack values), all spans need stable backing,
    // alignment and wrap checks, decoded code must be immutable/disjoint from
    // writes, and SSE exceptions must be masked when used.
    // Same-root reads/writes retain original order; none may be reordered.
};
namespace leaf_effect_detail {
class Machine;
struct BranchTrace {
    std::vector<bool> choices;size_t used=0;bool needs_choice=false;
    uint32_t last_pc=0;
    bool literal_indirect_calls=false;
    bool preparation_region=false; // Opt-in all-path caller mode;legacy leaf rules unchanged.
};
struct CallPolicy {void*context=nullptr;bool(*call)(void*,Machine&,uint32_t,uint32_t,uint32_t)=nullptr;};
inline int Register(ZydisRegister r){switch(r){
    case ZYDIS_REGISTER_EAX:return 0;case ZYDIS_REGISTER_ECX:return 1;
    case ZYDIS_REGISTER_EDX:return 2;case ZYDIS_REGISTER_EBX:return 3;
    case ZYDIS_REGISTER_ESP:return 4;case ZYDIS_REGISTER_EBP:return 5;
    case ZYDIS_REGISTER_ESI:return 6;case ZYDIS_REGISTER_EDI:return 7;default:return -1;}}
inline LeafValue Shift(LeafValue a,int64_t n){
    if(a.root==-2)return {};
    if(a.root==-1)return {-1,uint32_t(a.offset+n)};
    const auto offset=a.offset+n;if(offset< -1048576||offset>1048576)return {};
    return {a.root,offset};
}
inline LeafValue Add(LeafValue a,LeafValue b){
    if(a.root==-1)return Shift(b,a.offset);
    if(b.root==-1)return Shift(a,b.offset);
    return {};
}
class Machine {
    std::array<LeafValue,8> regs_;
    std::map<int64_t,LeafValue> stack_;
    std::optional<bool> zero_,less_,sign_;
    BoundedLeafEffects result_;
    unsigned x87_depth_=0;
    LeafValue Reg(ZydisRegister r)const {int n=Register(r);return n<0?LeafValue{}:regs_[n];}
    LeafValue Address(const ZydisDecodedOperand&o)const {
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY||
           (o.mem.segment!=ZYDIS_REGISTER_NONE&&o.mem.segment!=ZYDIS_REGISTER_DS&&o.mem.segment!=ZYDIS_REGISTER_SS))return {};
        LeafValue base=o.mem.base==ZYDIS_REGISTER_NONE?LeafValue{-1,0}:Reg(o.mem.base);
        LeafValue index{-1,0};
        if(o.mem.index!=ZYDIS_REGISTER_NONE){index=Reg(o.mem.index);if(index.root==-1)index.offset=uint32_t(index.offset*o.mem.scale);else if(o.mem.scale!=1)return {};}
        return Shift(Add(base,index),o.mem.disp.value);
    }
    LeafValue Read(const ZydisDecodedOperand&o)const {
        if(o.type==ZYDIS_OPERAND_TYPE_REGISTER&&o.size==32)return Reg(o.reg.value);
        if(o.type==ZYDIS_OPERAND_TYPE_IMMEDIATE)return {-1,uint32_t(o.imm.is_signed?o.imm.value.s:o.imm.value.u)};
        if(o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32){auto a=Address(o);if(a.root==4){auto p=stack_.find(a.offset);if(p!=stack_.end())return p->second;}}
        return {};
    }
    void Invalidate(LeafValue a,uint32_t bytes){
        if(a.root!=4)return;
        for(auto i=stack_.begin();i!=stack_.end();)if(i->first<a.offset+bytes&&a.offset<i->first+4)i=stack_.erase(i);else++i;
    }
    bool Access(uint32_t pc,LeafValue a,uint32_t bytes,bool read,bool write,uint32_t alignment=1){
        if(a.root==-2||!bytes||bytes>4096||result_.accesses.size()>=8192)return false;
        result_.accesses.push_back({pc,a,bytes,read,write,alignment});if(write)Invalidate(a,bytes);return true;
    }
public:
    Machine(){for(int i=0;i<8;++i)regs_[i]={i,0};}
    const auto& Registers()const{return regs_;}
    LeafValue PeekStack(int64_t at)const {auto p=stack_.find(at);return p==stack_.end()?LeafValue{}:p->second;}
    bool SetRegister(unsigned n,LeafValue v){if(n>=8||(n==4&&v.root!=4))return false;regs_[n]=v;return true;}
    bool AppendAccess(uint32_t pc,LeafValue a,uint32_t bytes,bool rd,bool wr,uint32_t align=1){return Access(pc,a,bytes,rd,wr,align);}
    void StoreFact(int64_t at,LeafValue value){Invalidate({4,at},4);stack_[at]=value;}
    void UsesSse(bool value){result_.uses_sse_arithmetic|=value;}
    std::optional<BoundedLeafEffects> Run(std::span<const uint8_t> code,uint32_t base=0,CallPolicy policy={},bool fallthrough=false,bool stack_parameters=false,BranchTrace*branches=nullptr,const std::array<LeafValue,4>*literal_parameters=nullptr){
        if(code.empty()||code.size()>4096)return {};
        result_.conditional_path=branches!=nullptr;
        if(stack_parameters)for(unsigned i=0;i<4;++i)stack_[4+4*i]=literal_parameters&&(*literal_parameters)[i].root==-1?(*literal_parameters)[i]:LeafValue{int(8+i),0};
        ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
        std::map<uint32_t,uint32_t> decoded;uint32_t at=0;
        for(unsigned step=0;step<4096;++step){
            if(at==code.size()&&fallthrough){result_.output_registers=regs_;return result_;}
            if(at>=code.size())return {};
            ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+at,code.size()-at,&in,op))||
               in.address_width!=32||in.stack_width!=32||in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            auto next=at+in.length;
            for(auto[p,n]:decoded)if(p!=at&&p<next&&at<p+n)return {};
            decoded[at]=in.length;result_.instruction_offsets.push_back(at);if(branches)branches->last_pc=base+at;
            auto binary=[&]{return in.operand_count_visible==2&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].size==32&&Register(op[0].reg.value)>=0;};
            if(in.mnemonic==ZYDIS_MNEMONIC_PUSH){
                if(in.operand_width!=32||in.operand_count_visible!=1)return {};
                if(op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE&&
                   (op[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[0].size!=32||Register(op[0].reg.value)<0))return {};
                auto v=Read(op[0]);
                // Memory PUSH would have an additional read; do not infer it.
                if(op[0].type==ZYDIS_OPERAND_TYPE_MEMORY)return {};
                regs_[4]=Shift(regs_[4],-4);if(regs_[4].root!=4||!Access(at,regs_[4],4,false,true))return {};
                stack_[regs_[4].offset]=v;
            }else if(in.mnemonic==ZYDIS_MNEMONIC_POP){
                if(in.operand_width!=32||in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[0].size!=32)return {};
                int n=Register(op[0].reg.value);if(n<0||n==4||regs_[4].root!=4)return {};
                auto p=stack_.find(regs_[4].offset);auto v=p==stack_.end()?LeafValue{}:p->second;
                if(!Access(at,regs_[4],4,true,false))return {};regs_[n]=v;regs_[4]=Shift(regs_[4],4);
            }else if(in.mnemonic==ZYDIS_MNEMONIC_RET){
                if(fallthrough)return {};
                if(in.operand_width!=32||regs_[4]!=LeafValue{4,0}||in.operand_count_visible>1||(branches&&x87_depth_))return {};
                uint32_t pop=0;if(in.operand_count_visible){if(op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||op[0].imm.value.u>65535)return {};pop=uint32_t(op[0].imm.value.u);}
                if(!Access(at,regs_[4],4,true,false))return {};regs_[4]=Shift(regs_[4],4+pop);result_.return_pop_bytes=pop;result_.output_registers=regs_;return result_;
            }else if(in.mnemonic==ZYDIS_MNEMONIC_CALL){
                if(!policy.call||in.operand_count_visible!=1)return {};
                const bool direct=op[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE&&op[0].imm.is_relative&&in.length==5;
                auto indirect=Read(op[0]);
                if(!direct&&!(branches&&branches->literal_indirect_calls&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[0].size==32&&indirect.root==-1))return {};
                regs_[4]=Shift(regs_[4],-4);if(regs_[4].root!=4||!Access(at,regs_[4],4,false,true))return {};
                stack_[regs_[4].offset]={-1,uint32_t(base+next)};
                const uint32_t target=direct?base+next+uint32_t(op[0].imm.value.s):uint32_t(indirect.offset);
                if(!policy.call(policy.context,*this,base+at,target,base+next))return {};
                zero_.reset();less_.reset();sign_.reset();
            }else if(branches&&(in.meta.category==ZYDIS_CATEGORY_COND_BR||in.meta.category==ZYDIS_CATEGORY_UNCOND_BR)){
                if(in.mnemonic!=ZYDIS_MNEMONIC_JMP&&in.mnemonic!=ZYDIS_MNEMONIC_JZ&&in.mnemonic!=ZYDIS_MNEMONIC_JNZ&&
                   in.mnemonic!=ZYDIS_MNEMONIC_JL&&in.mnemonic!=ZYDIS_MNEMONIC_JNL&&in.mnemonic!=ZYDIS_MNEMONIC_JBE&&
                   in.mnemonic!=ZYDIS_MNEMONIC_JB&&in.mnemonic!=ZYDIS_MNEMONIC_JNB&&in.mnemonic!=ZYDIS_MNEMONIC_JNBE&&
                   in.mnemonic!=ZYDIS_MNEMONIC_JLE&&in.mnemonic!=ZYDIS_MNEMONIC_JNLE&&in.mnemonic!=ZYDIS_MNEMONIC_JP&&in.mnemonic!=ZYDIS_MNEMONIC_JNP&&
                   !(branches->preparation_region&&(in.mnemonic==ZYDIS_MNEMONIC_JS||in.mnemonic==ZYDIS_MNEMONIC_JNS)))return {};
                if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||!op[0].imm.is_relative)return {};
                const int64_t target=int64_t(next)+op[0].imm.value.s;
                if(target<0||uint64_t(target)>code.size()||
                   (uint64_t(target)==code.size()&&!(fallthrough&&branches->preparation_region))||
                   (target<int64_t(next)&&!branches->preparation_region))return {};
                std::optional<bool>concrete;
                if(branches->preparation_region){
                    if(in.mnemonic==ZYDIS_MNEMONIC_JMP)concrete=true;
                    else if(zero_&&(in.mnemonic==ZYDIS_MNEMONIC_JZ||in.mnemonic==ZYDIS_MNEMONIC_JNZ))concrete=*zero_==(in.mnemonic==ZYDIS_MNEMONIC_JZ);
                    else if(less_&&(in.mnemonic==ZYDIS_MNEMONIC_JL||in.mnemonic==ZYDIS_MNEMONIC_JNL))concrete=*less_==(in.mnemonic==ZYDIS_MNEMONIC_JL);
                    else if(sign_&&(in.mnemonic==ZYDIS_MNEMONIC_JS||in.mnemonic==ZYDIS_MNEMONIC_JNS))concrete=*sign_==(in.mnemonic==ZYDIS_MNEMONIC_JS);
                    if(target<int64_t(next)&&!concrete)return {}; // No guessed backward edge.
                }
                bool take=in.mnemonic==ZYDIS_MNEMONIC_JMP;
                if(concrete)take=*concrete;
                else if(!take&&branches){
                    if(branches->used==branches->choices.size()){branches->needs_choice=true;return {};}
                    take=branches->choices[branches->used++];
                }else if(!take){
                    if(in.mnemonic==ZYDIS_MNEMONIC_JL){if(!less_)return {};take=*less_;}
                    else {if(!zero_)return {};take=*zero_==(in.mnemonic==ZYDIS_MNEMONIC_JZ);}
                }
                if(take)next=uint32_t(target);
            }else if(in.mnemonic==ZYDIS_MNEMONIC_JZ||in.mnemonic==ZYDIS_MNEMONIC_JNZ||in.mnemonic==ZYDIS_MNEMONIC_JL||in.mnemonic==ZYDIS_MNEMONIC_JMP){
                if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||!op[0].imm.is_relative)return {};
                bool take=in.mnemonic==ZYDIS_MNEMONIC_JMP;
                if(!take){if(in.mnemonic==ZYDIS_MNEMONIC_JL){if(!less_)return {};take=*less_;}
                    else {if(!zero_)return {};take=*zero_==(in.mnemonic==ZYDIS_MNEMONIC_JZ);}}
                if(take){int64_t target=int64_t(next)+op[0].imm.value.s;if(target<0||uint64_t(target)>code.size()||(!fallthrough&&uint64_t(target)==code.size()))return {};next=uint32_t(target);}
            }else{
                LeafValue assigned;bool assign=false,store=false;LeafValue stored;
                switch(in.mnemonic){
                case ZYDIS_MNEMONIC_MOV:
                    if(in.operand_count_visible!=2||op[1].size>32)return {};
                    if(branches&&branches->preparation_region&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&(op[0].size==8||op[0].size==16)){
                        const int n=Register(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,op[0].reg.value));
                        if(n<0||n==4)return {};regs_[n]={};break; // Partial value loses its full-root fact.
                    }
                    if(op[0].size!=32&&(op[0].type!=ZYDIS_OPERAND_TYPE_MEMORY||(op[0].size!=8&&op[0].size!=16)))return {};
                    if(binary()){assigned=Read(op[1]);assign=true;}
                    else if(op[0].type==ZYDIS_OPERAND_TYPE_MEMORY){stored=Read(op[1]);store=op[0].size==32;}else return {};
                    break;
                case ZYDIS_MNEMONIC_LEA:
                    if(!binary()||op[1].type!=ZYDIS_OPERAND_TYPE_MEMORY)return {};assigned=Address(op[1]);assign=true;break;
                case ZYDIS_MNEMONIC_CMP:{
                    if(!binary()||op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)return {};
                    auto a=Read(op[0]),b=Read(op[1]);zero_.reset();less_.reset();sign_.reset();
                    if(a.root==-1&&b.root==-1){zero_=uint32_t(a.offset)==uint32_t(b.offset);less_=int32_t(uint32_t(a.offset))<int32_t(uint32_t(b.offset));sign_=int32_t(uint32_t(a.offset)-uint32_t(b.offset))<0;}break;}
                case ZYDIS_MNEMONIC_ADD:case ZYDIS_MNEMONIC_SUB:
                    if(!binary()||(op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE&&!(branches&&branches->preparation_region)))return {};
                    {auto amount=Read(op[1]);if(amount.root!=-1)return {};less_.reset();assigned=Shift(Read(op[0]),int32_t(uint32_t(amount.offset))*(in.mnemonic==ZYDIS_MNEMONIC_SUB?-1ll:1ll));assign=true;}
                    sign_=assigned.root==-1?std::optional<bool>(int32_t(uint32_t(assigned.offset))<0):std::nullopt;zero_=assigned.root==-1?std::optional<bool>(assigned.offset==0):std::nullopt;break;
                case ZYDIS_MNEMONIC_INC:case ZYDIS_MNEMONIC_DEC:
                    if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[0].size!=32||Register(op[0].reg.value)<0)return {};
                    less_.reset();assigned=Shift(Read(op[0]),in.mnemonic==ZYDIS_MNEMONIC_DEC?-1:1);assign=true;
                    sign_=assigned.root==-1?std::optional<bool>(int32_t(uint32_t(assigned.offset))<0):std::nullopt;zero_=assigned.root==-1?std::optional<bool>(assigned.offset==0):std::nullopt;break;
                case ZYDIS_MNEMONIC_XOR:
                    if(!binary()||op[1].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[0].reg.value!=op[1].reg.value)return {};
                    less_.reset();sign_=false;assigned={-1,0};assign=true;zero_=true;break;
                case ZYDIS_MNEMONIC_MOVSS:case ZYDIS_MNEMONIC_MOVAPS:case ZYDIS_MNEMONIC_MOVUPS:
                case ZYDIS_MNEMONIC_ADDSS:case ZYDIS_MNEMONIC_SUBSS:case ZYDIS_MNEMONIC_MULSS:case ZYDIS_MNEMONIC_DIVSS:
                case ZYDIS_MNEMONIC_ADDPS:case ZYDIS_MNEMONIC_SUBPS:case ZYDIS_MNEMONIC_MULPS:case ZYDIS_MNEMONIC_DIVPS:
                case ZYDIS_MNEMONIC_XORPS:case ZYDIS_MNEMONIC_ANDPS:case ZYDIS_MNEMONIC_ORPS:case ZYDIS_MNEMONIC_SHUFPS:
                case ZYDIS_MNEMONIC_UNPCKLPS:case ZYDIS_MNEMONIC_UNPCKHPS:
                case ZYDIS_MNEMONIC_MOVLPS:case ZYDIS_MNEMONIC_MOVHPS:case ZYDIS_MNEMONIC_MOVLHPS:case ZYDIS_MNEMONIC_MOVHLPS:
                    for(unsigned i=0;i<in.operand_count_visible;++i)if(op[i].type==ZYDIS_OPERAND_TYPE_REGISTER&&
                       (op[i].reg.value<ZYDIS_REGISTER_XMM0||op[i].reg.value>ZYDIS_REGISTER_XMM7))return {};
                    if(in.mnemonic==ZYDIS_MNEMONIC_ADDSS||in.mnemonic==ZYDIS_MNEMONIC_SUBSS||in.mnemonic==ZYDIS_MNEMONIC_MULSS||in.mnemonic==ZYDIS_MNEMONIC_DIVSS||
                       in.mnemonic==ZYDIS_MNEMONIC_ADDPS||in.mnemonic==ZYDIS_MNEMONIC_SUBPS||in.mnemonic==ZYDIS_MNEMONIC_MULPS||in.mnemonic==ZYDIS_MNEMONIC_DIVPS)result_.uses_sse_arithmetic=true;
                    break;
                case ZYDIS_MNEMONIC_TEST:
                    if(!branches||in.operand_count_visible!=2||op[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||
                       !((op[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&op[1].reg.value==op[0].reg.value)||(branches->preparation_region&&op[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE))||
                       (!binary()&&!(branches->preparation_region&&(op[0].size==8||op[0].size==16)&&Register(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,op[0].reg.value))>=0)))return {};
                    zero_.reset();less_.reset();sign_.reset();
                    if(branches->preparation_region&&op[0].size==32){auto value=Read(op[0]);auto mask=Read(op[1]);if(value.root==-1&&mask.root==-1){const auto tested=uint32_t(value.offset)&uint32_t(mask.offset);zero_=tested==0;sign_=int32_t(tested)<0;less_=*sign_;}}break;
                case ZYDIS_MNEMONIC_AND:case ZYDIS_MNEMONIC_SHR:
                    if(!branches||!binary()||op[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||Register(op[0].reg.value)==4)return {};
                    assigned={};assign=true;zero_.reset();less_.reset();sign_.reset();break;
                case ZYDIS_MNEMONIC_FLD:case ZYDIS_MNEMONIC_FILD:
                case ZYDIS_MNEMONIC_FSTP:case ZYDIS_MNEMONIC_FADD:case ZYDIS_MNEMONIC_FMUL:case ZYDIS_MNEMONIC_FCOMIP:{
                    if(!branches)return {};
                    // Deliberately small whitelist: no FPU environment/control,
                    // implicit memory, integer stores, or unmodelled stack moves.
                    const bool load=in.mnemonic==ZYDIS_MNEMONIC_FLD||in.mnemonic==ZYDIS_MNEMONIC_FILD;
                    const bool compare=in.mnemonic==ZYDIS_MNEMONIC_FCOMIP;
                    if(compare){
                        if(in.operand_count_visible!=2||op[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[0].reg.value!=ZYDIS_REGISTER_ST0||
                           op[1].type!=ZYDIS_OPERAND_TYPE_REGISTER||op[1].reg.value<ZYDIS_REGISTER_ST0||op[1].reg.value>ZYDIS_REGISTER_ST7||
                           x87_depth_<=unsigned(op[1].reg.value-ZYDIS_REGISTER_ST0))return {};
                    }else if(in.mnemonic==ZYDIS_MNEMONIC_FSTP&&in.operand_count_visible==1&&op[0].type==ZYDIS_OPERAND_TYPE_REGISTER){
                        if(op[0].reg.value<ZYDIS_REGISTER_ST0||op[0].reg.value>ZYDIS_REGISTER_ST7||x87_depth_<=unsigned(op[0].reg.value-ZYDIS_REGISTER_ST0))return {};
                    }else{
                        if(in.operand_count_visible!=1||op[0].type!=ZYDIS_OPERAND_TYPE_MEMORY||
                           (op[0].size!=32&&op[0].size!=64)||(in.mnemonic==ZYDIS_MNEMONIC_FILD&&op[0].size!=32))return {};
                    }
                    if(load){if(x87_depth_>=8)return {};++x87_depth_;}
                    else {if(!x87_depth_)return {};if(compare||in.mnemonic==ZYDIS_MNEMONIC_FSTP)--x87_depth_;}
                    result_.uses_x87_arithmetic=true;
                    if(x87_depth_>result_.x87_peak_depth)result_.x87_peak_depth=x87_depth_;
                    zero_.reset();less_.reset();sign_.reset();break;
                }
                case ZYDIS_MNEMONIC_NOP:break;
                default:return {};
                }
                for(unsigned i=0;i<in.operand_count_visible;++i)if(op[i].type==ZYDIS_OPERAND_TYPE_MEMORY&&in.mnemonic!=ZYDIS_MNEMONIC_LEA){
                    const auto&o=op[i];auto a=Address(o);const bool rd=o.actions&ZYDIS_OPERAND_ACTION_MASK_READ,wr=o.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE;
                    const uint32_t alignment=o.size==128&&in.mnemonic!=ZYDIS_MNEMONIC_MOVUPS?16:1;
                    if(!o.size||(o.size&7)||!Access(at,a,o.size/8,rd,wr,alignment))return {};
                    if(store&&i==0&&a.root==4)stack_[a.offset]=stored;
                }
                if(assign){int n=Register(op[0].reg.value);if(n<0||(n==4&&assigned.root!=4))return {};regs_[n]=assigned;}
            }
            at=next;
        }
        return {}; // No finite bound: never infer a footprint from a prefix.
    }
};
} // namespace leaf_effect_detail
inline std::optional<BoundedLeafEffects> AnalyzeBoundedLeafEffects(std::span<const uint8_t>code,bool stack_parameters=false){return leaf_effect_detail::Machine{}.Run(code,0,{},false,stack_parameters);}
} // namespace temp_recomp
