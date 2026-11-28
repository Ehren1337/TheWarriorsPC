#pragma once
#include "xdk/vertex_program_source.h"
#include <bit>
#include <optional>
#include "xdk/viewport_publication.h"
#include <stdexcept>

namespace xdk {
// Raw source-library inputs. Keep MOV-copied floating bits separate from x87
// arithmetic so NaN payloads,signed zero and intermediate rounding survive.
struct FvfSystemInputs {
    uint32_t shader_flags=0,device_flags=0,fog_table_mode=0,z_enable=0,multisample=0;
    uint32_t super_x=0,super_y=0,z_scale=0,depth_limit=0,offset_x=0,offset_y=0;
    uint32_t unit=0,bias_default=0,bias_alternate=0;
    uint16_t precision=0x300;
};
struct FvfSystemPlan {
    unsigned variant=0,words=0;
    std::array<std::array<uint32_t,4>,2>constants{};
};
inline std::optional<FvfSystemPlan> PlanFvfSystemProgram(const FvfSystemInputs&in){
    if(!(in.shader_flags&2))return {};
    FvfSystemPlan plan;
    plan.variant=!in.fog_table_mode?0:(in.device_flags&2)?1:2;
    plan.words=plan.variant==1?44:48;
    using namespace viewport_publication_detail;
    // Preserve the source producer's load/store and arithmetic order,including
    // loads whose raw bit values are later overwritten by the alternate bias.
    const auto depth=in.z_enable==2?Store(Round(Multiply(Load(in.z_scale),Load(in.depth_limit)),in.precision)):Store(Load(in.unit));
    auto bias=Load(in.bias_default);
    if((in.device_flags&0x8000)&&in.multisample)bias=Load(in.bias_alternate);
    const auto x=Store(Round(Subtract(Load(in.offset_x),bias),in.precision));
    const auto y=Store(Round(Subtract(Load(in.offset_y),bias),in.precision));
    plan.constants[0]={in.super_x,in.super_y,in.z_scale,depth};
    plan.constants[1]={x,y,0,0};
    return plan;
}
// Original library tables are immutable. Capture once per device and retain
// native semantic owners only;neither table words nor GPU images are cached.
class FvfSystemPrograms {
    std::array<std::shared_ptr<const gpu::VertexProgram>,3>programs_{};
public:
    void Reset(){for(auto&p:programs_)p.reset();}
    template<class Read,class Factory>std::shared_ptr<const gpu::VertexProgram> Capture(
        const FvfSystemPlan&plan,Read&&read,Factory&&factory){
        if(plan.variant>=3||plan.words!=(plan.variant==1?44:48))
            throw std::invalid_argument("Native fixed system program shape is unsupported");
        if(programs_[plan.variant])return programs_[plan.variant];
        std::array<uint32_t,48>words{};
        for(unsigned n=0;n<plan.words;++n)words[n]=read(plan.variant,n);
        SourceVertexInstructions source(std::span<const uint32_t>(words).first(plan.words));
        std::vector<gpu::VertexInstruction>code;code.reserve(source.Size());
        for(size_t n=0;n<source.Size();++n)code.push_back(source.Read(n));
        auto captured=factory(std::move(code));
        if(!captured||captured->Size()!=source.Size())throw std::logic_error("Native fixed system program capture returned an invalid owner");
        programs_[plan.variant]=captured;return captured;
    }
};
}
