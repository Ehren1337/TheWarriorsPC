// Image-owned descriptors generated only from shared gather proofs.
#pragma once
#include "gather_primitive_regions.h"
#include <sstream>
#include <stdexcept>
namespace temp_recomp {
inline std::string GatherPrimitiveMetadata(const Analysis&a,const std::vector<GatherPrimitiveRegion>&regions){
    std::ostringstream o;o<<"#pragma once\n#include \"native_static_link_identity.h\"\n#include \"xdk/native_gather_primitive_scope.h\"\n#define IMAGE_NATIVE_GATHER_PRIMITIVE_COUNT "<<regions.size()<<"\n";
    o<<"#define IMAGE_NATIVE_GATHER_COLOCATED_OWNER_COUNT "<<GatherPrimitiveColocatedOwners(a,regions).size()<<"\n";
    auto binding=[&](GatherBinding b){o<<"{"<<(b.frame?"true":"false")<<","<<b.word<<","<<b.reg<<"u}";};
    auto index=[&](GatherIndex x){o<<"{temp_recomp::NativeGatherIndexKind("<<unsigned(x.kind)<<"),";binding(x.table);o<<","<<x.scale<<","<<x.stride_word<<"}";};
    auto witness=[&](uint32_t pc,uint32_t reg,GatherIndex x){o<<"{"<<pc<<","<<reg<<",";index(x);o<<"}";};
    auto name=[](uint32_t pc){char b[32];std::snprintf(b,sizeof(b),"sub_%08X",pc);return std::string(b);};
    for(size_t n=0;n<regions.size();++n){const auto&r=regions[n].effects;
        std::map<uint32_t,VertexAttributeWriterKind>writers;std::set<uint32_t>helpers;
        std::map<uint32_t,uint32_t>readonly;
        for(auto g:r.globals)readonly[g.address]=std::max(readonly[g.address],g.bytes);
        for(const auto&p:r.paths){for(auto c:p.calls)writers.emplace(c.writer.target,c.writer.kind);
            for(auto pc:p.helpers){const auto*call=a.InsnAt(pc);if(!call||call->flow!=Flow::Call)throw std::runtime_error("Gather helper call identity unavailable");helpers.insert(call->target);}}
        o<<"inline constexpr std::array<d3d::NativePrimitiveBinding,"<<writers.size()<<"> image_gather_bindings_"<<n<<"={{\n";
        for(auto[at,k]:writers)o<<"{temp_recomp::VertexAttributeWriterKind("<<unsigned(k)<<"),"<<at<<","<<at+kVertexAttributeWriterShapes[unsigned(k)].refill_operand+4<<"},\n";o<<"}};\n";
        for(auto pc:helpers){const auto body=a.Body(pc);if(body.empty()||body.front()!=pc)throw std::runtime_error("Gather helper body unavailable");const auto*last=a.InsnAt(body.back());if(!last)throw std::runtime_error("Gather helper end unavailable");readonly[pc]=body.back()+last->len-pc;
            o<<"extern \"C\" bool x86_native_identity_"<<name(pc)<<"();\n";}
        o<<"inline bool image_gather_link_check_"<<n<<"(){return d3d::NativePrimitiveBindingsValid(image_gather_bindings_"<<n<<")";
        for(auto pc:helpers)o<<" && x86_native_identity_"<<name(pc)<<"()";o<<";}\n";
        o<<"inline bool image_gather_code_"<<n<<"(){return temp_recomp::NativeStaticLinkIdentity<image_gather_link_check_"<<n<<">();}\n";
        o<<"inline constexpr std::array<int32_t,"<<r.immutable_frame_words.size()<<"> image_gather_words_"<<n<<"={";
        for(auto v:r.immutable_frame_words)o<<v<<",";o<<"};\n";
        o<<"inline constexpr std::array<temp_recomp::NativeBatchSpan,"<<readonly.size()<<"> image_gather_readonly_"<<n<<"={{\n";
        for(auto[at,bytes]:readonly)o<<"{"<<at<<","<<bytes<<"},\n";o<<"}};\n";
        for(size_t j=0;j<r.paths.size();++j){const auto&p=r.paths[j];const auto suffix=std::to_string(n)+"_"+std::to_string(j);
            o<<"inline constexpr std::array<temp_recomp::NativeGatherCondition,"<<p.conditions.size()<<"> image_gather_conditions_"<<suffix<<"={{\n";
            for(auto c:p.conditions){o<<"{";binding(c.binding);o<<","<<c.bytes<<","<<(c.nonzero?"true":"false")<<"},\n";}o<<"}};\n";
            o<<"inline constexpr std::array<temp_recomp::NativeGatherRead,"<<p.reads.size()<<"> image_gather_reads_"<<suffix<<"={{\n";
            for(auto rd:p.reads){o<<"{";binding(rd.binding);o<<",";index(rd.index);o<<","<<rd.offset<<","<<rd.bytes<<","<<rd.alignment<<","<<(rd.index_read?"true":"false")<<"},\n";}o<<"}};\n";
            o<<"inline constexpr std::array<temp_recomp::NativeGatherPrimitiveCall,"<<p.calls.size()<<"> image_gather_calls_"<<suffix<<"={{\n";
            for(auto c:p.calls){auto w=c.writer;o<<"{"<<w.call+5<<","<<w.target+kVertexAttributeWriterShapes[unsigned(w.kind)].refill_operand+4<<",temp_recomp::VertexAttributeWriterKind("<<unsigned(w.kind)<<"),"<<w.slot<<","<<w.callee_stack<<",";witness(w.call,c.index_register,c.index);o<<"},\n";}o<<"}};\n";
        }
        o<<"inline constexpr std::array<temp_recomp::NativeGatherReadPath,"<<r.paths.size()<<"> image_gather_read_paths_"<<n<<"={{\n";
        for(size_t j=0;j<r.paths.size();++j){auto c=r.paths[j].checkpoint;o<<"{image_gather_conditions_"<<n<<"_"<<j<<",image_gather_reads_"<<n<<"_"<<j<<",";witness(c.pc,c.reg,c.index);o<<"},\n";}o<<"}};\n";
        o<<"inline constexpr std::array<temp_recomp::NativeGatherPrimitivePath,"<<r.paths.size()<<"> image_gather_paths_"<<n<<"={{\n";
        for(size_t j=0;j<r.paths.size();++j)o<<"{image_gather_calls_"<<n<<"_"<<j<<"},\n";o<<"}};\n";
    }
    o<<"inline constexpr std::array<temp_recomp::NativeGatherPrimitiveRegion,"<<regions.size()<<"> image_native_gather_regions={{\n";
    for(size_t n=0;n<regions.size();++n){const auto&r=regions[n].effects;o<<"{{"<<r.begin<<","<<r.end<<","<<r.counter_register<<","<<r.count_word<<","<<r.frame_begin<<","<<r.frame_bytes<<","<<r.entry_reload_register<<"u,"<<r.entry_reload_word<<",image_gather_words_"<<n<<",image_gather_read_paths_"<<n<<",image_gather_readonly_"<<n<<",image_gather_code_"<<n<<"},"<<r.primitive<<",image_gather_paths_"<<n<<"},\n";}
    o<<"}};\n";
    for(size_t n=0;n<regions.size();++n)if(regions[n].effects.frame_inputs_invariant)
        o<<"inline constexpr auto image_gather_body_"<<n<<"=temp_recomp::BindProvedNativeGatherBody(image_native_gather_regions["<<n<<"]);\n";
    for(size_t n=0;n<regions.size();++n)for(auto pc:GatherPreparedCallSites(regions[n].effects))
        o<<"inline constexpr auto image_gather_call_"<<n<<"_"<<pc+5<<"=temp_recomp::PrepareNativeGatherCall<image_native_gather_regions["<<n<<"],"<<pc+5<<">();\n";
    for(size_t n=0;n<regions.size();++n){std::set<uint32_t>checkpoints;
        for(const auto&path:regions[n].effects.paths)checkpoints.insert(path.checkpoint.pc);
        for(uint32_t pc:checkpoints)o<<"inline constexpr auto image_gather_checkpoint_"<<n<<"_"<<pc<<"=temp_recomp::BindNativeGatherCheckpoint(image_native_gather_regions["<<n<<"],"<<pc<<"u);\n";
    }
    // Instantiate shared runtime specializations beside the host methods.
    // Checkpoint names come from proved metadata, never title-specific hooks.
    o<<"#define IMAGE_NATIVE_GATHER_STATIC_CHECKPOINTS(X)";
    for(size_t n=0;n<regions.size();++n){std::set<uint32_t>checkpoints;
        for(const auto&path:regions[n].effects.paths)checkpoints.insert(path.checkpoint.pc);
        for(uint32_t pc:checkpoints)o<<" X(image_gather_checkpoint_"<<n<<"_"<<pc<<")";
    }
    o<<"\n#define IMAGE_NATIVE_GATHER_STATIC_STORES(X)";
    for(size_t n=0;n<regions.size();++n)for(auto pc:GatherPreparedCallSites(regions[n].effects))o<<" X(image_gather_call_"<<n<<"_"<<pc+5<<")";
    o<<"\n";
    return o.str();
}
} // namespace temp_recomp
