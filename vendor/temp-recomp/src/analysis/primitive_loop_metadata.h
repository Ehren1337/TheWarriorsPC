// Image-owned addresses derived from strict shared structural proofs.
#pragma once
#include "primitive_loop_regions.h"
#include <cstdio>
#include <sstream>
namespace temp_recomp {
inline std::string PrimitiveLoopMetadata(const std::vector<PrimitiveLoopEffects>&regions){
    std::ostringstream o;o<<"#pragma once\n#include \"native_static_link_identity.h\"\n#include \"xdk/native_primitive_scope.h\"\n#define IMAGE_NATIVE_PRIMITIVE_COUNT "<<regions.size()<<"\n";
    for(size_t i=0;i<regions.size();++i){const auto&r=regions[i];
        std::map<uint32_t,VertexAttributeWriterKind>bindings;for(auto&s:r.schedules)for(auto c:s)bindings.emplace(c.target,c.kind);
        o<<"inline constexpr std::array<d3d::NativePrimitiveBinding,"<<bindings.size()<<"> image_primitive_bindings_"<<i<<"={{\n";
        for(auto[at,kind]:bindings)o<<"{temp_recomp::VertexAttributeWriterKind("<<unsigned(kind)<<"),"<<at<<","<<at+kVertexAttributeWriterShapes[unsigned(kind)].refill_operand+4<<"},\n";o<<"}};\n";
        o<<"inline bool image_primitive_link_check_"<<i<<"(){return d3d::NativePrimitiveBindingsValid(image_primitive_bindings_"<<i<<");}\n";
        o<<"inline bool image_primitive_helpers_"<<i<<"(){return temp_recomp::NativeStaticLinkIdentity<image_primitive_link_check_"<<i<<">();}\n";
        o<<"inline constexpr std::array<temp_recomp::NativePrimitiveField,"<<r.source_reads.size()<<"> image_primitive_fields_"<<i<<"={{\n";
        for(auto f:r.source_reads)o<<"{"<<f.offset<<","<<f.bytes<<","<<f.alignment<<"},\n";o<<"}};\n";
        for(size_t j=0;j<r.sources.size();++j){
            o<<"inline constexpr std::array<temp_recomp::NativePrimitiveField,"<<r.sources[j].reads.size()<<"> image_primitive_source_fields_"<<i<<"_"<<j<<"={{\n";
            for(auto f:r.sources[j].reads)o<<"{"<<f.offset<<","<<f.bytes<<","<<f.alignment<<"},\n";o<<"}};\n";
        }
        o<<"inline constexpr std::array<temp_recomp::NativePrimitiveSource,"<<r.sources.size()<<"> image_primitive_sources_"<<i<<"={{\n";
        for(size_t j=0;j<r.sources.size();++j){const auto&s=r.sources[j];o<<"{"<<s.register_index<<","<<s.stride<<","<<s.bias<<",image_primitive_source_fields_"<<i<<"_"<<j;if(r.indexed_count||r.witnessed_sources)o<<","<<(s.stack_root?"true":"false")<<","<<(s.nullable?"true":"false")<<","<<s.word_from_stack<<","<<s.presence_word_from_stack;if(r.witnessed_sources)o<<","<<(s.presence_from_root?"true":"false");o<<"},\n";}o<<"}};\n";
        o<<"inline constexpr std::array<temp_recomp::NativePrimitiveGlobal,"<<r.globals.size()<<"> image_primitive_globals_"<<i<<"={{\n";
        for(auto g:r.globals)o<<"{"<<g.address<<","<<g.bytes<<","<<g.alignment<<"},\n";o<<"}};\n";
        for(size_t j=0;j<r.schedules.size();++j){
            if(r.witnessed_sources)for(size_t k=0;k<r.schedules[j].size();++k){const auto&c=r.schedules[j][k];
                o<<"inline constexpr std::array<temp_recomp::NativePrimitiveRootWitness,"<<c.roots.size()<<"> image_primitive_roots_"<<i<<"_"<<j<<"_"<<k<<"={{\n";
                for(auto w:c.roots)o<<"{"<<w.source<<","<<w.register_index<<","<<w.word_from_stack<<","<<w.offset<<"},\n";o<<"}};\n";
            }
            o<<"inline constexpr std::array<temp_recomp::NativePrimitiveCall,"<<r.schedules[j].size()<<"> image_primitive_calls_"<<i<<"_"<<j<<"={{\n";
            for(size_t k=0;k<r.schedules[j].size();++k){const auto&c=r.schedules[j][k];o<<"{"<<c.call+5<<","<<c.target+kVertexAttributeWriterShapes[unsigned(c.kind)].refill_operand+4<<",temp_recomp::VertexAttributeWriterKind("<<unsigned(c.kind)<<"),"<<c.slot<<","<<c.callee_stack;
                if(r.witnessed_sources)o<<",image_primitive_roots_"<<i<<"_"<<j<<"_"<<k;o<<"},\n";
            }o<<"}};\n";
        }
        o<<"inline constexpr std::array<temp_recomp::NativePrimitiveSchedule,"<<r.schedules.size()<<"> image_primitive_schedules_"<<i<<"={{\n";
        for(size_t j=0;j<r.schedules.size();++j){o<<"{image_primitive_calls_"<<i<<"_"<<j;if(r.indexed_count||r.witnessed_sources)o<<","<<r.schedule_source_masks.at(j);o<<"},\n";}o<<"}};\n";
    }
    o<<"inline constexpr std::array<temp_recomp::NativePrimitiveRegion,"<<regions.size()<<"> image_native_primitive_regions={{\n";
    for(size_t i=0;i<regions.size();++i){const auto&r=regions[i];o<<"temp_recomp::PrepareNativePrimitiveRegion({"<<r.begin<<","<<r.end<<","<<r.primitive<<","<<r.stride<<","<<r.counter_register<<","<<r.source_word_from_scope_stack<<","<<r.frame_begin<<","<<r.frame_bytes<<",image_primitive_fields_"<<i<<",image_primitive_globals_"<<i<<",image_primitive_schedules_"<<i<<",image_primitive_helpers_"<<i; o<<","<<(r.source_from_register?std::to_string(r.source_register):"UINT32_MAX")<<","<<(r.source_from_register?r.source_register_bias:0)<<","<<r.fixed_vertices<<","<<r.vertices_per_iteration<<","<<(r.stack_count?"true":"false")<<","<<r.count_word_from_scope_stack<<",image_primitive_sources_"<<i;if(r.indexed_count||r.witnessed_sources)o<<","<<(r.indexed_count?"true":"false");if(r.witnessed_sources)o<<",true"; o<<"}),\n";}
    o<<"}};\n";
    for(size_t i=0;i<regions.size();++i)if(PrimitiveCallsCanPrepare(regions[i])){
        std::set<uint32_t>calls;for(const auto&schedule:regions[i].schedules)for(const auto&c:schedule)calls.insert(c.call+5);
        for(auto pc:calls)o<<"inline constexpr auto image_native_primitive_call_"<<i<<"_"<<pc<<"=temp_recomp::"<<(regions[i].stable_fp_control?"PrepareControlStableNativePrimitiveCall":"PrepareNativePrimitiveCall")<<"(image_native_primitive_regions["<<i<<"],"<<pc<<");\n";
    }
    o<<"#define IMAGE_NATIVE_PRIMITIVE_STATIC_STORES(F)";
    for(size_t i=0;i<regions.size();++i)if(PrimitiveCallsCanPrepare(regions[i])){
        std::map<uint32_t,VertexAttributeWriterKind>calls;
        for(const auto&schedule:regions[i].schedules)for(const auto&c:schedule)calls.emplace(c.call+5,c.kind);
        for(auto[pc,kind]:calls)o<<" \\\n F(temp_recomp::VertexAttributeWriterKind("<<unsigned(kind)<<"),image_native_primitive_call_"<<i<<"_"<<pc<<")";
    }
    o<<"\n";return o.str();
}
} // namespace temp_recomp
