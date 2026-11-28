// Static stack footprints for bounded original attribute call groups.
// This is input for runtime alias admission, not permission to omit it.
#pragma once
#include "vertex_attribute_groups.h"
#include <optional>
#include <string>
namespace temp_recomp {
struct AttributeFrameCall {uint32_t address,target;VertexAttributeWriterKind kind;int32_t callee_stack;};
struct AttributeFrameReadRoot {uint32_t register_index;int32_t begin;uint32_t bytes;};
struct AttributeFramePlan {
 VertexAttributeGroup group;
 int32_t frame_begin=0,end_stack=0;uint32_t frame_bytes=0;
 std::vector<AttributeFrameCall>calls;
 std::vector<AttributeFrameReadRoot>read_roots;
};
struct AttributeFrameAttempt {VertexAttributeGroup group;std::optional<AttributeFramePlan>plan;std::string rejection;};
class VertexAttributeFramePlans {
 const Analysis&an_;VertexAttributeGroups groups_;
 AttributeFrameAttempt Build(const VertexAttributeGroup&g)const{
  AttributeFrameAttempt out{g,{},""};AttributeFramePlan p;p.group=g;
  int64_t delta=0,low=0,high=0;size_t index=0;uint32_t changed=0;
  std::array<int64_t,8>read_low{},read_high{};uint32_t read_mask=0;
  auto saved_root=[](ZydisRegister reg)->int{
   switch(reg){case ZYDIS_REGISTER_EBX:return 3;case ZYDIS_REGISTER_EBP:return 5;
    case ZYDIS_REGISTER_ESI:return 6;case ZYDIS_REGISTER_EDI:return 7;default:return -1;}
  };
  auto fail=[&](const char*why){out.rejection=why;return out;};
  auto touch=[&](int64_t at,uint32_t bytes){
   if(!bytes||at<-65536||at+bytes>65536)return false;
   low=std::min(low,at);high=std::max(high,at+bytes);return true;
  };
  for(uint32_t pc=g.begin;pc<g.end;){
   const auto*flow=an_.InsnAt(pc);ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
   if(!flow||!an_.Decode(pc,in,ops)||!in.length||uint64_t(pc)+in.length>g.end)return fail("decode-or-group-extent");
   if(flow->flow==Flow::Call){
    if(index>=g.calls.size()||g.calls[index].address!=pc||g.calls[index].target!=flow->target)return fail("call-sequence");
    const auto&c=g.calls[index++];const unsigned kind=unsigned(c.kind);constexpr uint32_t args[]={12,20,20,8};
    if(kind>=4)return fail("writer-kind");
    const int64_t stack=delta-4;const uint32_t saved=kind==3?8:4;
    if(!touch(stack-saved-4,saved+8+args[kind]))return fail("frame-budget");
    p.calls.push_back({pc,c.target,c.kind,int32_t(stack)});delta+=args[kind];
   }else{
    // Parent discovery already excludes branches,unknown calls,pivots,unsafe
    // instructions and writes outside ESP. Reads need an additional proof:
    // an arbitrary input pointer could alias a record whose bytes we change.
    for(unsigned i=0;i<in.operand_count_visible;++i){const auto&op=ops[i];
     if(op.type==ZYDIS_OPERAND_TYPE_REGISTER&&(op.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)){
      const int root=saved_root(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,op.reg.value));
      if(root>=0)changed|=1u<<root;
     }
     if(op.type!=ZYDIS_OPERAND_TYPE_MEMORY||in.mnemonic==ZYDIS_MNEMONIC_LEA)continue;
     if(!op.size||op.size>128||(op.size&7))return fail("memory-width");
     if(op.mem.index!=ZYDIS_REGISTER_NONE)return fail("indexed-memory");
     if(op.mem.base==ZYDIS_REGISTER_ESP){
      if(!touch(delta+op.mem.disp.value,op.size/8))return fail("frame-budget");
     }else{
      const int root=saved_root(op.mem.base);
      if(root<0||(op.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE))return fail("unproved-memory-root");
      const int64_t at=op.mem.disp.value,last=at+op.size/8;
      if(at<-65536||last>65536)return fail("read-root-budget");
      if(!(read_mask&(1u<<root))){read_low[root]=at;read_high[root]=last;read_mask|=1u<<root;}
      else{read_low[root]=std::min(read_low[root],at);read_high[root]=std::max(read_high[root],last);}
     }
    }
    if(in.mnemonic==ZYDIS_MNEMONIC_PUSH){delta-=4;if(!touch(delta,4))return fail("frame-budget");}
    else if((in.mnemonic==ZYDIS_MNEMONIC_ADD||in.mnemonic==ZYDIS_MNEMONIC_SUB)&&
      in.operand_count_visible==2&&ops[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&ops[0].reg.value==ZYDIS_REGISTER_ESP){
     if(ops[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||ops[1].imm.value.u>1024)return fail("stack-adjustment");
     delta+=in.mnemonic==ZYDIS_MNEMONIC_ADD?int64_t(ops[1].imm.value.u):-int64_t(ops[1].imm.value.u);
    }
   }
   if(delta<-65536||delta>65536)return fail("stack-budget");
   pc+=in.length;
  }
  if(index!=g.calls.size()||index<2||high<=low)return fail("incomplete-group");
  if(read_mask&changed)return fail("mutable-read-root");
  for(unsigned root=0;root<8;++root)if(read_mask&(1u<<root))p.read_roots.push_back({root,int32_t(read_low[root]),uint32_t(read_high[root]-read_low[root])});
  p.frame_begin=int32_t(low);p.frame_bytes=uint32_t(high-low);p.end_stack=int32_t(delta);out.plan=std::move(p);return out;
 }
public:
 explicit VertexAttributeFramePlans(const Analysis&an):an_(an),groups_(an){}
 const auto&Writers()const{return groups_.Writers();}
 std::vector<AttributeFrameAttempt>Find(uint32_t entry)const{
  std::vector<AttributeFrameAttempt>out;for(const auto&g:groups_.Find(entry))out.push_back(Build(g));return out;
 }
};
} // namespace temp_recomp
