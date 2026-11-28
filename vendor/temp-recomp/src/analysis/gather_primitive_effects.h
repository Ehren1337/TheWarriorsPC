// Offline effects of a counted indexed/gather primitive. No replacement math,
// title addresses, runtime binding, backing leases or inferred ownership.
#pragma once
#include "primitive_loop_effects.h"
#include "branched_leaf_effects.h"
namespace temp_recomp {
struct GatherBinding {bool frame=true;int32_t word=0;unsigned reg=UINT32_MAX;bool operator==(const GatherBinding&)const=default;auto operator<=>(const GatherBinding&)const=default;};
struct GatherIndex {enum Kind{None,Iteration,Indirect16}kind=None;GatherBinding table;uint32_t scale=0;int32_t stride_word=INT32_MIN;bool operator==(const GatherIndex&)const=default;auto operator<=>(const GatherIndex&)const=default;};
struct GatherRead {GatherBinding binding;GatherIndex index;int32_t offset;uint32_t bytes,alignment;bool index_read=false;bool operator==(const GatherRead&)const=default;auto operator<=>(const GatherRead&)const=default;};
struct GatherCondition {GatherBinding binding;uint32_t bytes;bool nonzero;bool operator==(const GatherCondition&)const=default;auto operator<=>(const GatherCondition&)const=default;};
struct GatherCall {PrimitiveLoopCall writer;unsigned index_register;GatherIndex index;bool operator==(const GatherCall&)const=default;};
struct GatherCheckpoint {uint32_t pc=0,reg=UINT32_MAX;GatherIndex index;bool operator==(const GatherCheckpoint&)const=default;};
struct GatherPath {GatherCheckpoint checkpoint;std::vector<GatherCondition>conditions;std::vector<GatherRead>reads;std::vector<GatherCall>calls;std::vector<uint32_t>helpers;bool operator==(const GatherPath&)const=default;};
struct GatherPrimitiveEffects {
    uint32_t begin,end,loop_begin,primitive,counter_register;
    int32_t count_word,frame_begin;uint32_t frame_bytes,x87_peak=0;
    unsigned entry_reload_register=UINT32_MAX;int32_t entry_reload_word=0;
    std::vector<int32_t>immutable_frame_words;std::vector<PrimitiveLoopGlobal>globals;
    std::vector<GatherPath>paths;bool uses_sse=false;
    bool frame_inputs_invariant=false; // Set only after all-path writes/roots/helper proof succeeds.
};
struct GatherPrimitiveLeaf {uint32_t entry;const BranchedLeafEffects*effects;};
namespace gather_primitive_detail {
using I=primitive_loop_detail::Instruction;
using primitive_loop_detail::Reg;using primitive_loop_detail::Saved;
inline bool Full(const ZydisDecodedOperand&o){return o.type==ZYDIS_OPERAND_TYPE_REGISTER&&o.size==32&&Reg(o.reg.value)>=0;}
struct V {
    enum Kind{Unknown,Constant,Parameter,Frame,Index,ByteParameter}kind=Unknown;
    int64_t offset=0;GatherBinding binding;GatherIndex index;
    bool operator==(const V&)const=default;
};
inline V Shift(V v,int64_t n){if(v.kind==V::Unknown)return {};v.offset+=n;if(v.kind==V::Constant)v.offset=uint32_t(v.offset);else if(v.offset<-65536||v.offset>65536)return {};return v;}
inline V Multiply(V v,uint32_t n){if(v.kind==V::Constant)return {V::Constant,uint32_t(v.offset*n)};
    if(v.kind!=V::Index||v.offset||!n||n>4096||uint64_t(v.index.scale)*n>4096)return {};v.index.scale*=n;return v;}
struct State {
    uint32_t pc;int32_t sp=0;std::array<V,8>r;std::map<int32_t,V>stack;
    std::set<int32_t>poison;std::vector<GatherCondition>conditions;
    std::optional<std::pair<GatherBinding,uint32_t>>test;
    GatherPath path;std::array<V,8>checkpoint_registers;unsigned fp=0,steps=0;
};
class Analyzer {
    std::map<uint32_t,I>ins_;std::span<const PrimitiveWriterTarget>writers_;std::span<const GatherPrimitiveLeaf>leaves_;
    GatherPrimitiveEffects out_{};uint32_t latch_=0;bool have_frame_=false;int64_t low_=0,high_=0;
    std::set<int32_t>inputs_;std::vector<std::pair<int32_t,uint32_t>>writes_;uint32_t helper_work_=0;
    static uint32_t Target(const I&i){return i.at+i.in.length+uint32_t(i.op[0].imm.value.s);}
    static bool Direct(const I&i){return i.in.operand_width==32&&i.in.operand_count_visible==1&&i.op[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE&&i.op[0].imm.is_relative;}
    static GatherBinding Word(int32_t n){return {true,n,UINT32_MAX};}
    bool Frame(int64_t a,uint32_t n,bool write=false){
        if(!n||a<-65536||a+int64_t(n)>65536)return false;
        if(!have_frame_){low_=a;high_=a+n;have_frame_=true;}else{low_=std::min(low_,a);high_=std::max(high_,a+n);}
        if(write)writes_.push_back({int32_t(a),n});return true;
    }
    bool Input(State&s,int32_t word,uint32_t bytes=4){
        const int32_t aligned=word&~3;
        if(word<0||word>4096||!bytes||bytes>4||word+int32_t(bytes)>aligned+4||s.poison.count(aligned)||!Frame(word,bytes))return false;
        inputs_.insert(aligned);return true;
    }
    void Erase(State&s,int32_t at,uint32_t n){
        for(int64_t p=(at>=0?at/4:(int64_t(at)-3)/4)*4;p<int64_t(at)+n;p+=4)s.poison.insert(int32_t(p));
        for(auto p=s.stack.begin();p!=s.stack.end();)if(p->first<int64_t(at)+n&&at<p->first+4)p=s.stack.erase(p);else++p;
    }
    V Register(const State&s,ZydisRegister r)const {const int n=Reg(r);return n<0?V{}:s.r[n];}
    V Address(const State&s,const ZydisDecodedOperand&o)const {
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY||(o.mem.segment!=ZYDIS_REGISTER_NONE&&o.mem.segment!=ZYDIS_REGISTER_DS&&o.mem.segment!=ZYDIS_REGISTER_SS))return {};
        V v;if(o.mem.base==ZYDIS_REGISTER_ESP)v={V::Frame,s.sp};
        else if(o.mem.base==ZYDIS_REGISTER_NONE){if(o.mem.index!=ZYDIS_REGISTER_NONE)return {};return {V::Constant,uint32_t(o.mem.disp.value)};}
        else v=Register(s,o.mem.base);
        if(v.kind!=V::Frame&&v.kind!=V::Parameter)return {};
        if(o.mem.index!=ZYDIS_REGISTER_NONE){
            auto ix=Multiply(Register(s,o.mem.index),o.mem.scale);if(ix.kind!=V::Index||v.index.kind!=GatherIndex::None)return {};v.index=ix.index;
        }return Shift(v,o.mem.disp.value);
    }
    V Read(State&s,const ZydisDecodedOperand&o){
        if(o.type==ZYDIS_OPERAND_TYPE_IMMEDIATE)return {V::Constant,uint32_t(o.imm.value.u)};
        if(o.type==ZYDIS_OPERAND_TYPE_REGISTER){
            if(o.size==32){auto v=Register(s,o.reg.value);return v.kind==V::ByteParameter?V{}:v;}
            // Only explicitly loaded low bytes can carry a condition. AH/CH/
            // DH/BH are never mistaken for the corresponding low byte.
            if(o.size==8&&o.reg.value>=ZYDIS_REGISTER_AL&&o.reg.value<=ZYDIS_REGISTER_BL){auto v=Register(s,o.reg.value);return v.kind==V::ByteParameter&&v.offset==0&&v.index.kind==GatherIndex::None?v:V{};}
            return {};
        }
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY)return {};
        auto a=Address(s,o);
        if(a.kind==V::Frame&&a.index.kind==GatherIndex::None){
            if(o.size==32){auto p=s.stack.find(int32_t(a.offset));if(p!=s.stack.end())return p->second;}
            if((o.size==32||o.size==8)&&Input(s,int32_t(a.offset),o.size/8))return {o.size==8?V::ByteParameter:V::Parameter,0,Word(int32_t(a.offset))};
        }
        if(o.size==16&&a.kind==V::Parameter&&a.offset==0&&a.index.kind==GatherIndex::Iteration&&a.index.scale==2&&a.index.stride_word==INT32_MIN){
            GatherIndex ix{GatherIndex::Indirect16,a.binding,1};return {V::Index,0,{},ix};
        }return {};
    }
    bool Memory(State&s,const ZydisDecodedOperand&o,uint32_t align=1,bool index_read=false){
        if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY)return true;
        const bool rd=o.actions&ZYDIS_OPERAND_ACTION_MASK_READ,wr=o.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE;
        if(!o.size||(o.size&7)||o.size>128||(!rd&&!wr))return false;
        const auto a=Address(s,o);const uint32_t n=o.size/8;
        if(a.kind==V::Frame&&a.index.kind==GatherIndex::None){if(!Frame(a.offset,n,wr))return false;if(wr)Erase(s,int32_t(a.offset),n);return true;}
        if(wr)return false;
        if(a.kind==V::Constant){if(a.offset<0||uint64_t(a.offset)+n>UINT32_MAX||a.offset%align)return false;out_.globals.push_back({uint32_t(a.offset),n,align});return true;}
        if(a.kind!=V::Parameter||a.offset<-4096||a.offset+int64_t(n)>8192||s.path.reads.size()>=256)return false;
        // A nullable root cannot be read on its known-zero arm.
        for(auto c:s.conditions)if(c.binding==a.binding&&c.bytes==4&&!c.nonzero)return false;
        if(a.index.kind!=GatherIndex::None&&(!a.index.scale||a.index.scale>4096))return false;
        s.path.reads.push_back({a.binding,a.index,int32_t(a.offset),n,align,index_read});return true;
    }
    bool Normal(State&s,const I&i){
        const auto m=i.in.mnemonic;const auto&o=i.op;bool assign=false,store=false;V value,stored;
        switch(m){
        case ZYDIS_MNEMONIC_MOV:case ZYDIS_MNEMONIC_MOVZX:
            if(i.in.operand_count_visible!=2)return false;
            if(o[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&(o[0].size==32||o[0].size==8)){value=Read(s,o[1]);assign=true;}
            else if(m==ZYDIS_MNEMONIC_MOV&&o[0].type==ZYDIS_OPERAND_TYPE_MEMORY&&o[0].size==32){stored=Read(s,o[1]);store=true;}
            else return false;break;
        case ZYDIS_MNEMONIC_LEA:
            if(!Full(o[0])||o[1].type!=ZYDIS_OPERAND_TYPE_MEMORY)return false;value=Address(s,o[1]);assign=true;break;
        case ZYDIS_MNEMONIC_ADD:
            if(!Full(o[0]))return false;
            if(o[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE)value=Shift(Read(s,o[0]),int32_t(o[1].imm.value.u));
            else {auto a=Read(s,o[0]),b=Read(s,o[1]);if(a.kind==V::Parameter&&a.index.kind==GatherIndex::None&&b.kind==V::Index&&!b.offset){a.index=b.index;value=a;}}
            assign=true;break;
        case ZYDIS_MNEMONIC_SHL:
            if(!Full(o[0])||o[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||o[1].imm.value.u>12)return false;
            value=Multiply(Read(s,o[0]),1u<<o[1].imm.value.u);assign=true;break;
        case ZYDIS_MNEMONIC_IMUL:{
            if(i.in.operand_count_visible!=2||!Full(o[0])||o[1].type!=ZYDIS_OPERAND_TYPE_MEMORY||o[1].size!=32)return false;
            auto a=Read(s,o[0]),b=Address(s,o[1]);
            if(a.kind!=V::Index||a.offset||a.index.stride_word!=INT32_MIN||b.kind!=V::Frame||b.index.kind!=GatherIndex::None||!Input(s,int32_t(b.offset)))return false;
            a.index.stride_word=int32_t(b.offset);value=a;assign=true;break;}
        case ZYDIS_MNEMONIC_XOR:
            if(i.in.operand_count_visible!=2||!Full(o[0])||o[1].type!=ZYDIS_OPERAND_TYPE_REGISTER||o[0].reg.value!=o[1].reg.value)return false;
            value={V::Constant,0};assign=true;break;
        case ZYDIS_MNEMONIC_TEST:
            s.test.reset();if(o[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&o[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&o[0].reg.value==o[1].reg.value){
                auto a=Read(s,o[0]);if((a.kind==V::Parameter||a.kind==V::ByteParameter)&&a.offset==0&&a.index.kind==GatherIndex::None&&(o[0].size==32||o[0].size==8))s.test={{a.binding,o[0].size/8}};
            }break;
        case ZYDIS_MNEMONIC_FLD:case ZYDIS_MNEMONIC_FILD:
            if(i.in.operand_count_visible!=1||o[0].type!=ZYDIS_OPERAND_TYPE_MEMORY||o[0].size!=32)return false;
            if(s.fp>=8)return false;++s.fp;out_.x87_peak=std::max(out_.x87_peak,s.fp);break;
        case ZYDIS_MNEMONIC_FSTP:case ZYDIS_MNEMONIC_FADDP:case ZYDIS_MNEMONIC_FUCOMIP:
            if(m==ZYDIS_MNEMONIC_FSTP){
                if(i.in.operand_count_visible!=1||!((o[0].type==ZYDIS_OPERAND_TYPE_MEMORY&&o[0].size==32)||(o[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&o[0].reg.value==ZYDIS_REGISTER_ST0)))return false;
            }else if(i.in.operand_count_visible!=2||o[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||o[1].type!=ZYDIS_OPERAND_TYPE_REGISTER||
                o[0].reg.value!=(m==ZYDIS_MNEMONIC_FADDP?ZYDIS_REGISTER_ST1:ZYDIS_REGISTER_ST0)||o[1].reg.value!=(m==ZYDIS_MNEMONIC_FADDP?ZYDIS_REGISTER_ST0:ZYDIS_REGISTER_ST1))return false;
            if(s.fp<(m==ZYDIS_MNEMONIC_FSTP?1u:2u))return false;--s.fp;break;
        case ZYDIS_MNEMONIC_FMUL:
            if(i.in.operand_count_visible!=1||o[0].type!=ZYDIS_OPERAND_TYPE_MEMORY||o[0].size!=32||!s.fp)return false;break;
        case ZYDIS_MNEMONIC_FSQRT:if(i.in.operand_count_visible||!s.fp)return false;break;
        case ZYDIS_MNEMONIC_MOVSS:case ZYDIS_MNEMONIC_MOVAPS:case ZYDIS_MNEMONIC_MULSS:case ZYDIS_MNEMONIC_DIVSS:out_.uses_sse=true;break;
        case ZYDIS_MNEMONIC_LAHF:case ZYDIS_MNEMONIC_NOP:break;
        default:return false;
        }
        // Read addresses use the incoming register state, including MOV EAX,
        // [EAX+index]. Invalidating the destination first loses its source root.
        for(unsigned k=0;k<i.in.operand_count;++k)
            if(m!=ZYDIS_MNEMONIC_LEA&&!Memory(s,o[k],m==ZYDIS_MNEMONIC_MOVAPS?16:1,m==ZYDIS_MNEMONIC_MOVZX&&value.kind==V::Index))return false;
        for(unsigned k=0;k<i.in.operand_count;++k){
            if(o[k].type==ZYDIS_OPERAND_TYPE_REGISTER&&(o[k].actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)){
                const int r=Reg(o[k].reg.value);if(r>=0){if(r==4||unsigned(r)==out_.counter_register)return false;s.r[r]={};}
            }
        }
        if(assign){const int r=Reg(o[0].reg.value);if(r<0||r==4||unsigned(r)==out_.counter_register)return false;
            if(o[0].size!=32&&value.kind!=V::ByteParameter)value={};s.r[r]=value;
            if(!s.path.checkpoint.pc&&Saved(r)&&value.kind==V::Index&&!value.offset&&value.index.scale==1&&value.index.stride_word==INT32_MIN){
                if(s.sp||std::any_of(s.path.reads.begin(),s.path.reads.end(),[](const auto&read){return !read.index_read;}))return false;
                s.path.checkpoint={i.at+i.in.length,unsigned(r),value.index};s.checkpoint_registers=s.r;
            }
        }
        if(store){auto a=Address(s,o[0]);if(a.kind!=V::Frame||a.index.kind!=GatherIndex::None)return false;s.stack[int32_t(a.offset)]=stored;}
        if(m!=ZYDIS_MNEMONIC_TEST)s.test.reset();return true;
    }
    bool Writer(State&s,const I&i,const PrimitiveWriterTarget&w){
        const unsigned kind=unsigned(w.kind);constexpr uint32_t args[]={12,20,20,8};if(kind>=4)return false;
        auto p=s.stack.find(s.sp);if(p==s.stack.end()||p->second.kind!=V::Constant)return false;
        uint32_t slot=uint32_t(p->second.offset);if(kind==1&&slot==UINT32_MAX)slot=0;if(slot>=16)return false;
        // A preserved register must still witness the selected source index.
        // The iteration counter alone cannot certify an indirect index.
        unsigned reg=UINT32_MAX;GatherIndex index;
        for(unsigned n:{7u,6u,3u,5u})if(n!=out_.counter_register&&s.r[n].kind==V::Index&&!s.r[n].offset&&s.r[n].index.stride_word==INT32_MIN){reg=n;index=s.r[n].index;break;}
        if(reg==UINT32_MAX||!index.scale||!s.path.checkpoint.pc)return false;
        // Saved input roots must remain stable even if other saved registers
        // become temporary index witnesses later in the original loop.
        for(auto read:s.path.reads)if(!read.binding.frame&&s.r[read.binding.reg]!=V{V::Parameter,0,read.binding})return false;
        for(auto c:s.conditions)if(!c.binding.frame&&s.r[c.binding.reg]!=V{V::Parameter,0,c.binding})return false;
        const uint32_t saved=kind==3?8:4;const int32_t low=s.sp-4-int32_t(saved)-4;
        if(!Frame(low,args[kind]+4+saved+4,true))return false;
        s.path.calls.push_back({{i.at,w.entry,w.kind,slot,s.sp-4},reg,index});
        if(s.path.calls.size()>kPrimitiveMaxCalls)return false;Erase(s,low,args[kind]+4+saved+4);
        for(unsigned n:{0u,1u,2u})s.r[n]={};s.sp+=args[kind];s.test.reset();return true;
    }
    bool Helper(State&s,const I&i,const BranchedLeafEffects&leaf){
        if(!leaf.code_bytes||leaf.code_bytes>4096||leaf.paths.empty()||leaf.paths.size()>128||s.fp+leaf.x87_peak_depth>8)return false;
        const auto saved=s.r;std::array<V,8>bindings=s.r;bindings[4]={V::Frame,s.sp-4};
        std::array<V,8>joined{};bool first=true;
        auto substitute=[&](LeafValue x){if(x.root==-2)return V{};if(x.root==-1)return V{V::Constant,uint32_t(x.offset)};return x.root>=0&&x.root<8?Shift(bindings[x.root],x.offset):V{};};
        if(!Frame(s.sp-4,4,true))return false;Erase(s,s.sp-4,4);
        for(const auto&path:leaf.paths){
            if(!path.conditional_path||path.return_pop_bytes||path.output_registers[4]!=LeafValue{4,4})return false;
            for(auto access:path.accesses){
                if(++helper_work_>1048576)return false;
                if(access.pc_offset>=leaf.code_bytes||!access.bytes||access.bytes>16||!access.alignment||access.alignment>16||(access.alignment&(access.alignment-1))||(!access.read&&!access.write))return false;
                const auto a=substitute(access.address);
                if(a.kind==V::Frame&&a.index.kind==GatherIndex::None){
                    if(!Frame(a.offset,access.bytes,access.write))return false;
                    if(access.write)Erase(s,int32_t(a.offset),access.bytes);
                }else if(access.write)return false;
                else if(a.kind==V::Constant){if(a.offset<0||uint64_t(a.offset)+access.bytes>UINT32_MAX||a.offset%access.alignment)return false;out_.globals.push_back({uint32_t(a.offset),access.bytes,access.alignment});}
                else if(a.kind==V::Parameter){if(s.path.reads.size()>=8192)return false;
                    for(auto c:s.conditions)if(c.binding==a.binding&&c.bytes==4&&!c.nonzero)return false;
                    s.path.reads.push_back({a.binding,a.index,int32_t(a.offset),access.bytes,access.alignment});
                }else return false;
            }
            for(unsigned r=0;r<8;++r){auto v=substitute(path.output_registers[r]);if(first)joined[r]=v;else if(joined[r]!=v)joined[r]={};}
            first=false;out_.uses_sse|=path.uses_sse_arithmetic;
        }
        joined[4]={};s.r=joined;for(unsigned r:{3u,5u,6u,7u})if(s.r[r]!=saved[r])return false;
        out_.x87_peak=std::max(out_.x87_peak,s.fp+leaf.x87_peak_depth);s.path.helpers.push_back(i.at);s.test.reset();return true;
    }
    static bool Condition(State&s,GatherCondition c){
        for(auto old:s.conditions)if(old.binding==c.binding&&old.bytes==c.bytes)return old.nonzero==c.nonzero;
        if(s.conditions.size()>=8)return false;s.conditions.push_back(c);return true;
    }
public:
    std::optional<GatherPrimitiveEffects> Run(std::span<const uint8_t>code,uint32_t base,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers,std::span<const GatherPrimitiveLeaf>leaves){
        if(code.empty()||code.size()>4096||uint64_t(base)+code.size()>UINT32_MAX||primitive<1||primitive>10||writers.empty())return {};
        writers_=writers;leaves_=leaves;out_.begin=base;out_.end=base+uint32_t(code.size());out_.primitive=primitive;
        std::set<uint32_t>targets;for(auto w:writers)if(!w.entry||unsigned(w.kind)>=4||!targets.insert(w.entry).second||(w.entry>=base&&w.entry<out_.end))return {};
        for(auto l:leaves)if(!l.entry||!l.effects||!targets.insert(l.entry).second||(l.entry>=base&&l.entry<out_.end))return {};
        ZydisDecoder d;ZydisDecoderInit(&d,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
        for(uint32_t n=0;n<code.size();){I i{};i.at=base+n;
            if(!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&d,code.data()+n,code.size()-n,&i.in,i.op.data()))||!i.in.length||i.in.address_width!=32||i.in.stack_width!=32||
               i.in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
            if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL&&(!Direct(i)||i.in.length!=5||!targets.count(Target(i))))return {};
            ins_.emplace(i.at,i);n+=i.in.length;if(ins_.size()>512)return {};
        }
        if(ins_.size()<6)return {};auto p=std::prev(ins_.end());const auto back=p->second;
        if(back.in.mnemonic!=ZYDIS_MNEMONIC_JB||!Direct(back))return {};out_.loop_begin=Target(back);
        const auto cmp=(--p)->second,inc=(--p)->second,limit=(--p)->second;latch_=limit.at;
        if(cmp.in.mnemonic!=ZYDIS_MNEMONIC_CMP||inc.in.mnemonic!=ZYDIS_MNEMONIC_INC||limit.in.mnemonic!=ZYDIS_MNEMONIC_MOV||
           !Full(inc.op[0])||!Saved(Reg(inc.op[0].reg.value))||!Full(cmp.op[0])||!Full(cmp.op[1])||!Full(limit.op[0])||
           cmp.op[0].reg.value!=inc.op[0].reg.value||cmp.op[1].reg.value!=limit.op[0].reg.value||cmp.op[0].reg.value==cmp.op[1].reg.value||
           limit.op[1].type!=ZYDIS_OPERAND_TYPE_MEMORY||limit.op[1].size!=32||limit.op[1].mem.base!=ZYDIS_REGISTER_ESP||limit.op[1].mem.index!=ZYDIS_REGISTER_NONE||
           (limit.op[1].mem.segment!=ZYDIS_REGISTER_SS&&limit.op[1].mem.segment!=ZYDIS_REGISTER_NONE)||
           limit.op[1].mem.disp.value<0||limit.op[1].mem.disp.value>4096||(limit.op[1].mem.disp.value&3))return {};
        out_.counter_register=Reg(inc.op[0].reg.value);out_.count_word=int32_t(limit.op[1].mem.disp.value);
        if(out_.loop_begin<base||out_.loop_begin>=latch_||!ins_.count(out_.loop_begin))return {};
        if(out_.loop_begin!=base){
            const auto&jump=ins_.begin()->second;auto load=std::next(ins_.begin());
            if(jump.in.mnemonic!=ZYDIS_MNEMONIC_JMP||!Direct(jump)||jump.at+jump.in.length!=out_.loop_begin||load==ins_.end()||load->first!=out_.loop_begin)return {};
            const auto&i=load->second;
            if(i.in.mnemonic!=ZYDIS_MNEMONIC_MOV||!Full(i.op[0])||i.op[1].type!=ZYDIS_OPERAND_TYPE_MEMORY||i.op[1].size!=32||i.op[1].mem.base!=ZYDIS_REGISTER_ESP||
               i.op[1].mem.index!=ZYDIS_REGISTER_NONE||i.op[1].mem.disp.value<0||i.op[1].mem.disp.value>4096||(i.op[1].mem.disp.value&3)||Target(jump)!=i.at+i.in.length)return {};
            if(i.op[1].mem.segment!=ZYDIS_REGISTER_SS&&i.op[1].mem.segment!=ZYDIS_REGISTER_NONE)return {};
            out_.entry_reload_register=Reg(i.op[0].reg.value);out_.entry_reload_word=int32_t(i.op[1].mem.disp.value);
        }
        for(const auto&[at,i]:ins_){
            if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR||i.in.mnemonic==ZYDIS_MNEMONIC_JMP){if(!Direct(i)||!ins_.count(Target(i)))return {};
                if(at!=back.at&&(Target(i)<=at||Target(i)>=latch_))return {};
            }else if(i.in.meta.category==ZYDIS_CATEGORY_RET||i.in.meta.category==ZYDIS_CATEGORY_INTERRUPT||i.in.meta.category==ZYDIS_CATEGORY_SYSTEM)return {};
        }
        State initial{};initial.pc=out_.loop_begin;
        for(unsigned r:{3u,5u,6u,7u})initial.r[r]={V::Parameter,0,{false,0,r}};
        initial.r[out_.counter_register]={V::Index,0,{},GatherIndex{GatherIndex::Iteration,{},1}};
        if(!Input(initial,out_.count_word))return {};
        std::vector<State>todo{initial};unsigned work=0,finished=0;
        while(!todo.empty()){
            State s=std::move(todo.back());todo.pop_back();
            for(;;){if(++work>32768||++s.steps>512||!ins_.count(s.pc))return {};const auto&i=ins_.at(s.pc);const uint32_t next=i.at+i.in.length;
                if(i.at==latch_){
                    if(s.sp||s.fp||s.path.calls.empty()||s.path.calls.back().writer.slot!=0||
                       std::count_if(s.path.calls.begin(),s.path.calls.end(),[](const auto&c){return c.writer.slot==0;})!=1||
                       s.r[out_.counter_register]!=initial.r[out_.counter_register]||++finished>128)return {};
                    s.path.conditions=s.conditions;std::sort(s.path.conditions.begin(),s.path.conditions.end());
                    std::sort(s.path.reads.begin(),s.path.reads.end());s.path.reads.erase(std::unique(s.path.reads.begin(),s.path.reads.end()),s.path.reads.end());
                    if(s.path.reads.empty()||s.path.reads.size()>64)return {};
                    const auto selected=s.path.calls.back().index;unsigned index_reads=0;
                    if(!s.path.checkpoint.pc||s.path.checkpoint.pc<out_.loop_begin||s.path.checkpoint.pc>=latch_||
                       s.path.checkpoint.index.kind!=selected.kind||s.path.checkpoint.index.table!=selected.table)return {};
                    for(const auto&call:s.path.calls)if(call.index.kind!=selected.kind||call.index.table!=selected.table)return {};
                    for(auto c:s.conditions)if(!c.binding.frame&&s.checkpoint_registers[c.binding.reg]!=V{V::Parameter,0,c.binding})return {};
                    for(const auto&read:s.path.reads){
                        if(!read.binding.frame&&s.checkpoint_registers[read.binding.reg]!=V{V::Parameter,0,read.binding})return {};
                        if(read.index_read){
                            if(selected.kind!=GatherIndex::Indirect16||read.binding!=selected.table||read.index.kind!=GatherIndex::Iteration||
                               read.index.scale!=2||read.index.stride_word!=INT32_MIN||read.offset||read.bytes!=2)return {};++index_reads;
                        }else if(read.index.kind!=GatherIndex::None&&(read.index.kind!=selected.kind||read.index.table!=selected.table))return {};
                    }
                    if(index_reads!=(selected.kind==GatherIndex::Indirect16?1u:0u))return {};
                    if(std::find(out_.paths.begin(),out_.paths.end(),s.path)==out_.paths.end())out_.paths.push_back(std::move(s.path));break;
                }
                if(i.in.mnemonic==ZYDIS_MNEMONIC_PUSH){
                    if(i.in.operand_width!=32||i.in.operand_count_visible!=1||
                       (i.op[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE?(i.op[0].size!=8&&i.op[0].size!=32):i.op[0].size!=32))return {};
                    auto v=Read(s,i.op[0]);if(!Memory(s,i.op[0]))return {};s.sp-=4;if(!Frame(s.sp,4,true))return {};Erase(s,s.sp,4);s.stack[s.sp]=v;s.test.reset();
                }else if(i.in.mnemonic==ZYDIS_MNEMONIC_CALL){
                    const uint32_t to=Target(i);auto writer=std::find_if(writers.begin(),writers.end(),[&](auto w){return w.entry==to;});
                    if(writer!=writers.end()){if(!Writer(s,i,*writer))return {};}
                    else {auto leaf=std::find_if(leaves.begin(),leaves.end(),[&](auto l){return l.entry==to;});if(leaf==leaves.end()||!Helper(s,i,*leaf->effects))return {};}
                }else if(i.in.meta.category==ZYDIS_CATEGORY_COND_BR){
                    if((i.in.mnemonic!=ZYDIS_MNEMONIC_JZ&&i.in.mnemonic!=ZYDIS_MNEMONIC_JNZ&&i.in.mnemonic!=ZYDIS_MNEMONIC_JNP)||todo.size()>=128)return {};
                    auto branch=s;branch.pc=Target(i);
                    if(s.test&&(i.in.mnemonic==ZYDIS_MNEMONIC_JZ||i.in.mnemonic==ZYDIS_MNEMONIC_JNZ)){
                        const bool nonzero=i.in.mnemonic==ZYDIS_MNEMONIC_JNZ;const auto[key,bytes]=*s.test;
                        const bool yes=Condition(branch,{key,bytes,nonzero}),no=Condition(s,{key,bytes,!nonzero});
                        if(yes)todo.push_back(std::move(branch));if(!no)break;
                    }else todo.push_back(std::move(branch));s.test.reset();
                }else if(i.in.mnemonic==ZYDIS_MNEMONIC_JMP){s.pc=Target(i);continue;}
                else if(!Normal(s,i))return {};s.pc=next;
            }
        }
        if(out_.paths.empty()||!have_frame_)return {};
        for(auto word:inputs_)for(auto[a,n]:writes_)if(a<word+4&&word<int64_t(a)+n)return {};
        if(out_.entry_reload_register!=UINT32_MAX&&!inputs_.count(out_.entry_reload_word))return {};
        out_.immutable_frame_words.assign(inputs_.begin(),inputs_.end());out_.frame_begin=int32_t(low_);out_.frame_bytes=uint32_t(high_-low_);
        std::sort(out_.globals.begin(),out_.globals.end(),[](auto a,auto b){return std::tie(a.address,a.bytes,a.alignment)<std::tie(b.address,b.bytes,b.alignment);});
        out_.globals.erase(std::unique(out_.globals.begin(),out_.globals.end()),out_.globals.end());
        if(out_.globals.size()>7||out_.immutable_frame_words.size()>16||out_.frame_bytes>65536)return {};
        out_.frame_inputs_invariant=true;
        return out_;
    }
};
} // namespace gather_primitive_detail
inline std::optional<GatherPrimitiveEffects> AnalyzeGatherPrimitiveEffects(std::span<const uint8_t>code,uint32_t base,uint32_t primitive,std::span<const PrimitiveWriterTarget>writers,std::span<const GatherPrimitiveLeaf>leaves={}){
    return gather_primitive_detail::Analyzer{}.Run(code,base,primitive,writers,leaves);
}
// Select only sites with one ordinal per path and one common ABI/witness.
// Other sites retain the ordinary native writer API;this is not a new body proof.
inline std::set<uint32_t> GatherPreparedCallSites(const GatherPrimitiveEffects&r){
    using Signature=std::tuple<uint32_t,VertexAttributeWriterKind,uint32_t,int32_t,unsigned,uint32_t>;
    std::map<uint32_t,Signature>signatures;std::set<uint32_t>ambiguous;
    for(const auto&path:r.paths){std::set<uint32_t>seen;
        for(const auto&c:path.calls){const auto&w=c.writer;
            if(!seen.insert(w.call).second||w.call>UINT32_MAX-5||unsigned(w.kind)>=4)ambiguous.insert(w.call);
            Signature signature{w.target,w.kind,w.slot,w.callee_stack,c.index_register,c.index.scale};
            auto[old,inserted]=signatures.emplace(w.call,signature);if(!inserted&&old->second!=signature)ambiguous.insert(w.call);
        }
    }
    std::set<uint32_t>result;for(const auto&[pc,signature]:signatures)if(!ambiguous.count(pc))result.insert(pc);return result;
}
} // namespace temp_recomp
