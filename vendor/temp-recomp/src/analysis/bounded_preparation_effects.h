// Offline caller/helper composition. No runtime publication, hook or lease.
#pragma once
#include "bounded_leaf_effects.h"
#include <algorithm>
#include <set>
namespace temp_recomp {
struct PreparationLeaf {uint32_t entry;const BoundedLeafEffects*effects;};
struct PreparationAlias {LeafValue left;uint32_t left_bytes;LeafValue right;uint32_t right_bytes;};
struct PreparationUpload {uint32_t call,first,words;LeafValue source,callee_stack;};
struct PreparationLeafCall {uint32_t call,target;std::array<LeafValue,8>bindings;std::array<LeafValue,4>stack_arguments;};
struct PreparationSpecializedLeaf {BoundedLeafEffects effects;std::vector<uint32_t>closure;};
struct PreparationSpecialization {void*context=nullptr;std::optional<PreparationSpecializedLeaf>(*resolve)(void*,uint32_t,const std::array<LeafValue,4>&)=nullptr;};
struct BoundedPreparationEffects {
    uint32_t begin,end;BoundedLeafEffects memory;
    std::vector<uint32_t>closed_helpers;
    std::vector<PreparationAlias>aliases;
    std::vector<PreparationUpload>uploads;
    std::vector<PreparationLeafCall>leaf_calls;
    std::vector<LeafAccess>domains;
};
// One canonical dependency list for metadata guards and emitted default wrappers.
// closed_helpers includes transitive/literal-callback dependencies,not just calls
// visible in the caller. Keep every dependency,even on a zero-upload path.
inline std::set<uint32_t>PreparationHelperEntries(const BoundedPreparationEffects&effects){
    std::set<uint32_t>entries(effects.closed_helpers.begin(),effects.closed_helpers.end());
    for(const auto&call:effects.leaf_calls)entries.insert(call.target);
    return entries;
}
namespace preparation_effect_detail {
inline LeafValue Substitute(LeafValue v,const std::array<LeafValue,8>&bindings,const std::array<LeafValue,4>&arguments){
    if(v.root==-1||v.root==-2)return v;
    if(v.root>=8&&v.root<12)return leaf_effect_detail::Shift(arguments[v.root-8],v.offset);
    if(v.root<0||v.root>=8)return {};return leaf_effect_detail::Shift(bindings[v.root],v.offset);
}
class Composer {
    uint32_t base_,writer_;std::span<const PreparationLeaf>leaves_;PreparationSpecialization specialize_;BoundedPreparationEffects result_;
    bool Separate(LeafValue a,uint32_t an,LeafValue b,uint32_t bn){
        if(a.root==-2||b.root==-2||!an||!bn)return false;
        // Equal symbolic roots permit exact compile-time separation. Other
        // roots still need physical-alias/runtime backing admission.
        if(a.root==b.root)return !(a.offset<b.offset+bn&&b.offset<a.offset+an);
        return true; // Whole-region domain closure retains this obligation.
    }
    bool Leaf(leaf_effect_detail::Machine&m,uint32_t pc,const PreparationLeaf&leaf){
        if(!leaf.effects||result_.leaf_calls.size()>=8)return false;
        const auto bindings=m.Registers();const auto&p=*leaf.effects;
        if(p.conditional_path||p.uses_x87_arithmetic||bindings[4].root!=4||p.return_pop_bytes>16||(p.return_pop_bytes&3)||p.output_registers[4]!=LeafValue{4,4+p.return_pop_bytes})return false;
        std::array<LeafValue,4>arguments;
        for(unsigned i=0;i<4;++i)arguments[i]=m.PeekStack(bindings[4].offset+4+4*i);
        // Preserve every cross-root nonalias obligation from the leaf proof;
        // two helper parameters may become disjoint slices of one caller stack.
        for(const auto&a:p.accesses)if(a.write)for(const auto&b:p.accesses)if(a.address.root!=b.address.root){
            auto left=Substitute(a.address,bindings,arguments),right=Substitute(b.address,bindings,arguments);
            if(!Separate(left,a.bytes,right,b.bytes))return false;
        }
        for(auto a:p.accesses){a.address=Substitute(a.address,bindings,arguments);a.pc_offset=leaf.entry+a.pc_offset-base_;
            if(!m.AppendAccess(a.pc_offset,a.address,a.bytes,a.read,a.write,a.alignment))return false;}
        for(unsigned i=0;i<8;++i)if(!m.SetRegister(i,Substitute(p.output_registers[i],bindings,arguments)))return false;
        m.UsesSse(p.uses_sse_arithmetic);result_.leaf_calls.push_back({pc,leaf.entry,bindings,arguments});return true;
    }
    bool Upload(leaf_effect_detail::Machine&m,uint32_t pc){
        if(result_.uploads.size()>=8)return false;const auto regs=m.Registers();const auto stack=regs[4];
        if(stack.root!=4||regs[0].root!=-1)return false;
        auto first=m.PeekStack(stack.offset+4),source=m.PeekStack(stack.offset+8);
        if(first.root!=-1||source.root==-2)return false;
        const uint32_t f=uint32_t(first.offset)+96,n=uint32_t(regs[0].offset);
        // This frame/protocol proof covers the small no-allocation writer path.
        if(!n||(n&3)||n>124||f>=192||n>4*(192-f))return false;
        // Original recognized primitive frame: return,three saved registers,
        // optional refill return and the two arguments. Conditional writes
        // are invalidated conservatively, never treated as guaranteed values.
        if(!Separate({4,stack.offset-16},28,source,n*4))return false;
        m.StoreFact(stack.offset-4,regs[3]);m.StoreFact(stack.offset-8,regs[6]);m.StoreFact(stack.offset-12,regs[7]);m.StoreFact(stack.offset-16,{});
        if(!m.SetRegister(0,{})||!m.SetRegister(1,{-1,0})||!m.SetRegister(2,{})||!m.SetRegister(4,leaf_effect_detail::Shift(stack,4)))return false;
        result_.uploads.push_back({pc,f,n,source,stack});return true;
    }
public:
    Composer(uint32_t base,uint32_t writer,std::span<const PreparationLeaf>leaves,PreparationSpecialization specialize={}):base_(base),writer_(writer),leaves_(leaves),specialize_(specialize){result_.begin=base;}
    static bool Call(void*ctx,leaf_effect_detail::Machine&m,uint32_t pc,uint32_t target,uint32_t){
        auto&self=*static_cast<Composer*>(ctx);
        if(target==self.writer_)return self.Upload(m,pc);
        for(const auto&leaf:self.leaves_)if(leaf.entry==target)return self.Leaf(m,pc,leaf);
        if(self.specialize_.resolve){
            const auto regs=m.Registers();if(regs[4].root!=4)return false;std::array<LeafValue,4>arguments;
            for(unsigned i=0;i<4;++i)arguments[i]=m.PeekStack(regs[4].offset+4+4*i);
            auto proof=self.specialize_.resolve(self.specialize_.context,target,arguments);
            if(proof&&self.Leaf(m,pc,{target,&proof->effects})){
                self.result_.closed_helpers.insert(self.result_.closed_helpers.end(),proof->closure.begin(),proof->closure.end());return true;
            }
        }
        return false; // Opaque callback: no enclosing native scope inferred.
    }
    std::optional<BoundedPreparationEffects>Run(std::span<const uint8_t>code,leaf_effect_detail::BranchTrace*branches=nullptr,bool allow_empty=false){
        if(!writer_||uint64_t(base_)+code.size()>UINT32_MAX)return {};
        auto proof=leaf_effect_detail::Machine{}.Run(code,base_,{this,Call},true,false,branches);if(!proof||(!allow_empty&&result_.uploads.empty()))return {};
        result_.memory=std::move(*proof);result_.end=base_+code.size();
        // Stack facts also depend on stores elsewhere in the caller. Close
        // nonalias obligations over ALL caller/helper accesses and primitive
        // frames/sources,not only over an individual helper's arguments.
        auto domains=result_.memory.accesses;
        for(auto x:result_.uploads){domains.push_back({0,{4,x.callee_stack.offset-16},28,true,true});domains.push_back({0,x.source,x.words*4,true,false});}
        std::sort(domains.begin(),domains.end(),[](auto a,auto b){return a.address.root!=b.address.root?a.address.root<b.address.root:a.address.offset<b.address.offset;});
        for(auto x:domains){
            if(x.address.root==-2||!x.bytes)return {};x.pc_offset=0;x.alignment=1;
            auto&out=result_.domains;
            if(!out.empty()&&out.back().address.root==x.address.root&&out.back().address.offset+out.back().bytes>=x.address.offset){
                auto&last=out.back();auto end=std::max(last.address.offset+last.bytes,x.address.offset+x.bytes);
                if(end-last.address.offset>UINT32_MAX)return {};last.bytes=uint32_t(end-last.address.offset);last.read|=x.read;last.write|=x.write;
            }else out.push_back(x);
        }
        // Adjacent read-only fields may share a small padded object span.
        // Never cross a write domain or join distant absolute globals.
        std::vector<LeafAccess>compact;
        for(auto x:result_.domains){
            if(!compact.empty()&&!x.write&&!compact.back().write&&compact.back().address.root==x.address.root&&
               x.address.offset-compact.back().address.offset-compact.back().bytes<=64){
                auto&last=compact.back();last.bytes=uint32_t(x.address.offset+x.bytes-last.address.offset);last.read|=x.read;
            }else compact.push_back(x);
        }
        result_.domains=std::move(compact);
        // One existing caller stack frame may include padding between locals.
        // Admit its complete bounded writable frame once,as the original native
        // caller contract does;object/global domains remain precise.
        std::optional<LeafAccess>frame;
        for(auto x:result_.domains)if(x.address.root==4){if(!frame)frame=x;else{
            auto first=std::min(frame->address.offset,x.address.offset),last=std::max(frame->address.offset+frame->bytes,x.address.offset+x.bytes);
            if(last-first>65536)return {};frame->address.offset=first;frame->bytes=uint32_t(last-first);frame->read|=x.read;frame->write|=x.write;}}
        if(frame){auto&out=result_.domains;out.erase(std::remove_if(out.begin(),out.end(),[](auto x){return x.address.root==4;}),out.end());out.push_back(*frame);
            std::sort(out.begin(),out.end(),[](auto a,auto b){return a.address.root!=b.address.root?a.address.root<b.address.root:a.address.offset<b.address.offset;});}
        if(result_.domains.size()>64)return {};
        for(size_t i=0;i<result_.domains.size();++i)for(size_t j=i+1;j<result_.domains.size();++j){auto a=result_.domains[i],b=result_.domains[j];
            if(a.address.root!=b.address.root&&(a.write||b.write))result_.aliases.push_back({a.address,a.bytes,b.address,b.bytes});}
        return result_;
    }
};
} // namespace preparation_effect_detail
// writer must be the exact verified inline primitive;leaves must be verified
// original helpers without host overrides. This models only caller/helper memory.
// Primitive source/frame and device/arena/publication contracts remain explicit
// uploads,with separate validated runtime admission. Never omit that protocol.
inline std::optional<BoundedPreparationEffects>AnalyzeBoundedPreparationEffects(
    std::span<const uint8_t>code,uint32_t base,uint32_t writer,std::span<const PreparationLeaf>leaves){
    return preparation_effect_detail::Composer(base,writer,leaves).Run(code);
}
} // namespace temp_recomp
