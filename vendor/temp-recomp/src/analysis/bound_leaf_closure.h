// Call-site-specialized pure helpers. Literal arguments may resolve a bounded
// loop or a register-indirect call;unknown targets/branches remain barriers.
#pragma once
#include "bounded_preparation_effects.h"
#include <algorithm>
namespace temp_recomp {
struct BoundLeafCode {uint32_t entry;std::span<const uint8_t>bytes;std::vector<uint32_t>instruction_addresses;};
struct BoundLeafCodeProvider {void*context;std::optional<BoundLeafCode>(*get)(void*,uint32_t);};
class BoundLeafClosureAnalyzer {
    struct Budget {unsigned calls=0;size_t instructions=0,accesses=0;};
    BoundLeafCodeProvider provider_;unsigned call_limit_,depth_=0;Budget own_budget_;Budget*budget_;uint32_t base_=0;std::vector<uint32_t>closure_;
    BoundLeafClosureAnalyzer(BoundLeafCodeProvider provider,unsigned limit,unsigned depth,Budget*budget)
        :provider_(provider),call_limit_(limit),depth_(depth),budget_(budget){}
    static bool Call(void*context,leaf_effect_detail::Machine&m,uint32_t,uint32_t target,uint32_t){
        auto&self=*static_cast<BoundLeafClosureAnalyzer*>(context);if(self.depth_>=8||++self.budget_->calls>self.call_limit_)return false;
        const auto bindings=m.Registers();if(bindings[4].root!=4)return false;std::array<LeafValue,4>arguments;
        for(unsigned i=0;i<4;++i)arguments[i]=m.PeekStack(bindings[4].offset+4+4*i);
        BoundLeafClosureAnalyzer child(self.provider_,self.call_limit_,self.depth_+1,self.budget_);auto proof=child.Analyze(target,arguments);if(!proof)return false;
        for(const auto&a:proof->effects.accesses)if(a.write)for(const auto&b:proof->effects.accesses)if(a.address.root!=b.address.root){
            const auto left=preparation_effect_detail::Substitute(a.address,bindings,arguments),right=preparation_effect_detail::Substitute(b.address,bindings,arguments);
            if(left.root==-2||right.root==-2||(left.root==right.root&&left.offset<right.offset+b.bytes&&right.offset<left.offset+a.bytes))return false;
        }
        for(auto a:proof->effects.accesses){a.address=preparation_effect_detail::Substitute(a.address,bindings,arguments);a.pc_offset=target+a.pc_offset-self.base_;
            if(!m.AppendAccess(a.pc_offset,a.address,a.bytes,a.read,a.write,a.alignment))return false;}
        for(unsigned i=0;i<8;++i)if(!m.SetRegister(i,preparation_effect_detail::Substitute(proof->effects.output_registers[i],bindings,arguments)))return false;
        m.UsesSse(proof->effects.uses_sse_arithmetic);self.closure_.insert(self.closure_.end(),proof->closure.begin(),proof->closure.end());return true;
    }
public:
    explicit BoundLeafClosureAnalyzer(BoundLeafCodeProvider provider,unsigned call_limit=32)
        :provider_(provider),call_limit_(std::min(call_limit,256u)),budget_(&own_budget_){}
    BoundLeafClosureAnalyzer(const BoundLeafClosureAnalyzer&)=delete;
    BoundLeafClosureAnalyzer&operator=(const BoundLeafClosureAnalyzer&)=delete;
    BoundLeafClosureAnalyzer(BoundLeafClosureAnalyzer&&)=delete;
    BoundLeafClosureAnalyzer&operator=(BoundLeafClosureAnalyzer&&)=delete;
    std::optional<PreparationSpecializedLeaf>Analyze(uint32_t entry,const std::array<LeafValue,4>&arguments){
        // A new root invocation owns a fresh budget. Children retain the shared
        // budget for this invocation,so recursion cannot reset its limits.
        closure_.clear();base_=0;
        if(budget_==&own_budget_)own_budget_={};
        if(!provider_.get||depth_>8)return {};auto code=provider_.get(provider_.context,entry);if(!code||code->entry!=entry||code->bytes.empty()||code->bytes.size()>4096||code->instruction_addresses.empty())return {};
        base_=entry;closure_.push_back(entry);leaf_effect_detail::BranchTrace trace;trace.preparation_region=true;trace.literal_indirect_calls=true;
        auto proof=leaf_effect_detail::Machine{}.Run(code->bytes,entry,{this,Call},false,true,&trace,&arguments);
        if(!proof||trace.needs_choice||trace.used||proof->uses_x87_arithmetic||proof->return_pop_bytes>16||(proof->return_pop_bytes&3))return {};
        for(auto pc:proof->instruction_offsets)if(!std::binary_search(code->instruction_addresses.begin(),code->instruction_addresses.end(),entry+pc))return {};
        for(const auto&a:proof->accesses)if(a.write&&a.address.root==4&&a.address.offset<4&&a.address.offset+a.bytes>0)return {}; // Return slot is not scratch storage.
        budget_->instructions+=proof->instruction_offsets.size();budget_->accesses+=proof->accesses.size();if(budget_->instructions>32768||budget_->accesses>32768)return {};
        for(unsigned r:{3u,5u,6u,7u})if(proof->output_registers[r]!=LeafValue{int(r),0})return {};
        if(proof->output_registers[4]!=LeafValue{4,4+proof->return_pop_bytes})return {};
        proof->conditional_path=false;std::sort(closure_.begin(),closure_.end());closure_.erase(std::unique(closure_.begin(),closure_.end()),closure_.end());
        return PreparationSpecializedLeaf{std::move(*proof),std::move(closure_)};
    }
};
} // namespace temp_recomp
