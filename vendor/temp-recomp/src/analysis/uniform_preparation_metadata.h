// Game-owned descriptors and identity guards for automatically discovered scopes.
#pragma once
#include "uniform_preparation_effects.h"
#include <sstream>
#include <tuple>
#include <cstdio>
namespace temp_recomp {
inline std::vector<UniformPreparationEffects>SelectUniformPreparationsForEmission(std::vector<UniformPreparationEffects>candidates){
    std::sort(candidates.begin(),candidates.end(),[](const auto&a,const auto&b){if(a.owner!=b.owner)return a.owner<b.owner;if(a.effects.begin!=b.effects.begin)return a.effects.begin<b.effects.begin;return a.effects.end>b.effects.end;});
    std::vector<UniformPreparationEffects>out;
    for(auto&c:candidates){bool overlap=false;for(auto&p:out)if(c.owner==p.owner&&c.effects.begin<p.effects.end&&p.effects.begin<c.effects.end)overlap=true;
        if(!overlap)out.push_back(std::move(c));}return out;
}
inline std::string UniformPreparationMetadata(const std::vector<UniformPreparationEffects>&regions,uint32_t writer){
    std::ostringstream o;o<<"#pragma once\n#include \"native_static_link_identity.h\"\n#include \"cpu/x86_ops.h\"\n#include \"native_preparation_transaction.h\"\n#define IMAGE_NATIVE_PREPARATION_COUNT "<<regions.size()<<"\n";
    auto name=[](uint32_t pc){char b[32];std::snprintf(b,sizeof(b),"sub_%08X",pc);return std::string(b);};
    for(size_t i=0;i<regions.size();++i){const auto&r=regions[i].effects;
        const auto helpers=PreparationHelperEntries(r);
        // Identity is checked in the default wrapper's own TU,after its weak
        // alias declaration. Other TUs must not redeclare a host override weak
        // or assume two external function names necessarily have distinct code.
        for(auto pc:helpers)o<<"extern \"C\" bool x86_native_identity_"<<name(pc)<<"();\n";
        if(helpers.empty())o<<"inline bool image_preparation_helpers_"<<i<<"(){return true;}\n";
        else{
            o<<"inline bool image_preparation_link_check_"<<i<<"(){return true";
            for(auto pc:helpers)o<<" && x86_native_identity_"<<name(pc)<<"()";o<<";}\n";
            o<<"inline bool image_preparation_helpers_"<<i<<"(){return temp_recomp::NativeStaticLinkIdentity<image_preparation_link_check_"<<i<<">();}\n";
        }
        o<<"inline constexpr std::array<temp_recomp::NativePreparationDomain,"<<r.domains.size()<<"> image_preparation_domains_"<<i<<"={{\n";
        for(auto d:r.domains)o<<"{"<<d.address.root<<","<<d.address.offset<<","<<d.bytes<<","<<(unsigned(d.read)|unsigned(d.write)*2)<<"},\n";o<<"}};\n";
        o<<"inline constexpr std::array<temp_recomp::NativePreparationUpload,"<<r.uploads.size()<<"> image_preparation_uploads_"<<i<<"={{\n";
        for(auto u:r.uploads)o<<"{"<<u.call+5<<","<<u.first<<","<<u.words<<","<<u.source.root<<","<<u.source.offset<<","<<u.callee_stack.offset<<"},\n";o<<"}};\n";
        std::set<std::tuple<int,int64_t,uint32_t,uint32_t>>aligned;
        for(auto a:r.memory.accesses)if(a.alignment>1)aligned.emplace(a.address.root,a.address.offset,a.bytes,a.alignment);
        o<<"inline constexpr std::array<temp_recomp::NativePreparationAlignment,"<<aligned.size()<<"> image_preparation_alignments_"<<i<<"={{\n";
        for(auto[root,offset,bytes,alignment]:aligned)o<<"{"<<root<<","<<offset<<","<<bytes<<","<<alignment<<"},\n";o<<"}};\n";
    }
    o<<"inline constexpr std::array<temp_recomp::NativePreparationRegion,"<<regions.size()<<"> image_native_preparation_regions={{\n";
    for(size_t i=0;i<regions.size();++i){auto&r=regions[i].effects;o<<"{"<<r.begin<<","<<r.end<<","<<writer<<","<<writer+InlineConstantWriter::make_space_return_offset<<",image_preparation_domains_"<<i<<",image_preparation_uploads_"<<i<<",image_preparation_alignments_"<<i<<",image_preparation_helpers_"<<i<<"},\n";}
    o<<"}};\n";return o.str();
}
} // namespace temp_recomp
