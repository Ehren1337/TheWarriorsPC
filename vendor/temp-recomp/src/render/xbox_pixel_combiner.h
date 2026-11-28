/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Semantic native pixel combiners. No console definitions, addresses or tokens.
#pragma once
#include <array>
#include "xbox_pixel_texture.h"
#include "xbox_pixel_arithmetic.h"
#include <cstdint>
#include <memory>
#include <string>
#include <stdexcept>
#include <cstdarg>
#include <cstdio>
namespace gpu {
enum class CombinerRegister : uint8_t { Zero, Constant0, Constant1, Fog, Diffuse, Specular, Texture0, Texture1, Texture2, Texture3, Temporary0, Temporary1, Sum, Product };
enum class CombinerMapping : uint8_t { Positive, Invert, Expand, ExpandNegated, HalfBias, HalfBiasNegated, Identity, Negate };
enum class CombinerDestination : uint8_t { Discard, Diffuse, Specular, Texture0, Texture1, Texture2, Texture3, Temporary0, Temporary1 };
enum class CombinerScale : uint8_t { Identity, BiasHalf, Double, BiasHalfDouble, Quadruple, Half };
struct CombinerInput { CombinerRegister reg=CombinerRegister::Zero; CombinerMapping mapping=CombinerMapping::Positive; bool alpha=false; };
struct CombinerLane {
    std::array<CombinerInput,4> inputs{}; // A,B,C,D
    CombinerDestination ab=CombinerDestination::Discard,cd=CombinerDestination::Discard,sum=CombinerDestination::Discard;
    CombinerScale mapping=CombinerScale::Identity;
    bool dot_ab=false,dot_cd=false,mux=false,ab_blue_alpha=false,cd_blue_alpha=false;
};
struct CombinerStage { CombinerLane rgb,alpha; };
struct CombinerFinal { std::array<CombinerInput,7> inputs{}; bool enabled=false,clamp_sum=false,invert_specular=false,invert_temporary=false; };
struct PixelCombinerDescription {
    std::array<CombinerStage,8> stages{};
    CombinerFinal final;
    PixelTextureRouting textures;
    PixelConstantBindings constants;
    uint8_t stage_count=0;
    bool unique_constant0=false,unique_constant1=false,mux_high_bit=false;
    bool adjust_texture_modes=true; // Definition option; published hardware modes are exact.
};
// Conservative data dependencies of the final colour/alpha on the four
// initial texture registers. Arithmetic is unchanged;both halves read the
// previous register bank before RGB/alpha writes are committed in emitter order.
inline uint8_t CombinerTextureInputs(const PixelCombinerDescription&p)noexcept{
    struct Dep{uint8_t rgb=0,alpha=0;};std::array<Dep,14>regs{};
    for(unsigned i=0;i<4;++i)regs[unsigned(CombinerRegister::Texture0)+i]={uint8_t(1u<<i),uint8_t(1u<<i)};
    regs[unsigned(CombinerRegister::Temporary0)].alpha=1;
    auto input=[&](const CombinerInput&i){
        if(i.reg==CombinerRegister::Sum)return i.alpha?uint8_t(0):uint8_t(regs[unsigned(CombinerRegister::Specular)].rgb|regs[unsigned(CombinerRegister::Temporary0)].rgb);
        const auto&d=regs[unsigned(i.reg)];return i.alpha?d.alpha:d.rgb;
    };
    struct Results{uint8_t ab,cd,sum;};
    auto evaluate=[&](const CombinerLane&l){
        const uint8_t ab=input(l.inputs[0])|input(l.inputs[1]),cd=input(l.inputs[2])|input(l.inputs[3]);
        return Results{ab,cd,uint8_t(ab|cd|(l.mux?regs[unsigned(CombinerRegister::Temporary0)].alpha:0))};
    };
    auto commit=[&](const CombinerLane&l,const Results&v,bool alpha){
        auto write=[&](CombinerDestination dest,uint8_t dep,bool blue){
            if(dest==CombinerDestination::Discard)return;
            const auto reg=unsigned(dest)+unsigned(CombinerRegister::Diffuse)-unsigned(CombinerDestination::Diffuse);
            if(alpha)regs[reg].alpha=dep;else{regs[reg].rgb=dep;if(blue)regs[reg].alpha=dep;}
        };
        write(l.ab,v.ab,l.ab_blue_alpha);write(l.cd,v.cd,l.cd_blue_alpha);write(l.sum,v.sum,false);
    };
    for(unsigned n=0;n<p.stage_count;++n){
        const auto&st=p.stages[n];
        for(const auto*l:{&st.rgb,&st.alpha})for(const auto&i:l->inputs)if(i.reg==CombinerRegister::Product)return 15;
        auto rgb=evaluate(st.rgb),alpha=evaluate(st.alpha);commit(st.rgb,rgb,false);commit(st.alpha,alpha,true);
    }
    if(!p.final.enabled){auto d=regs[unsigned(CombinerRegister::Temporary0)];
        // The implicit final can add the combiner-written specular RGB under
        // dynamic fog/final controls. Keep those texture dependencies too.
        return d.rgb|d.alpha|regs[unsigned(CombinerRegister::Specular)].rgb;}
    if(p.final.inputs[4].reg==CombinerRegister::Product||p.final.inputs[5].reg==CombinerRegister::Product)return 15;
    regs[unsigned(CombinerRegister::Product)].rgb=input(p.final.inputs[4])|input(p.final.inputs[5]);
    uint8_t mask=0;for(unsigned i:{0u,1u,2u,3u,6u})mask|=input(p.final.inputs[i]);return mask;
}
class PixelCombinerProgram {
    PixelCombinerDescription description_;
    uint64_t key_=1469598103934665603ull;
    uint8_t texture_inputs_=15;
public:
    explicit PixelCombinerProgram(PixelCombinerDescription description):description_(description) {
        auto add=[&](uint8_t value){key_=(key_^value)*1099511628211ull;};
        for(const char* p="native-pixel-combiner-v2";*p;++p)add(uint8_t(*p));
        if(description.stage_count>8)throw std::invalid_argument("Too many native pixel stages");
        auto input=[&](const CombinerInput& in){
            if(in.reg>CombinerRegister::Product||in.mapping>CombinerMapping::Negate)throw std::invalid_argument("Invalid native combiner input");
            add(uint8_t(in.reg));add(uint8_t(in.mapping));add(in.alpha);
        };
        add(description.adjust_texture_modes);add(description.stage_count);add(description.unique_constant0);add(description.unique_constant1);add(description.mux_high_bit);
        for(unsigned i=0;i<description.stage_count;++i)for(const auto* lane:{&description.stages[i].rgb,&description.stages[i].alpha}){
            for(const auto& in:lane->inputs)input(in);
            if(lane->ab>CombinerDestination::Temporary1||lane->cd>CombinerDestination::Temporary1||lane->sum>CombinerDestination::Temporary1||lane->mapping>CombinerScale::Half)throw std::invalid_argument("Invalid native combiner output");
            add(uint8_t(lane->ab));add(uint8_t(lane->cd));add(uint8_t(lane->sum));add(uint8_t(lane->mapping));
            add(lane->dot_ab);add(lane->dot_cd);add(lane->mux);add(lane->ab_blue_alpha);add(lane->cd_blue_alpha);
        }
        add(description.final.enabled);
        if(description.final.enabled){for(const auto& in:description.final.inputs)input(in);add(description.final.clamp_sum);add(description.final.invert_specular);add(description.final.invert_temporary);}
        for(const auto& route:description.textures.stages){
            if(route.mapping>PixelDotMapping::Complement||route.input_stage>15)throw std::invalid_argument("Invalid native pixel texture route");
            add(uint8_t(route.mapping));add(route.input_stage);
            for(auto sign:route.clip){if(sign>PixelClipSign::AtLeastZero)throw std::invalid_argument("Invalid native pixel clip sign");add(uint8_t(sign));}
        }
        // Constant bindings affect CPU values, not generated shader identity.
        auto binding=[](PixelConstantSource source){if(source>PixelConstantSource::Literal)throw std::invalid_argument("Invalid native pixel constant binding");};
        for(auto source:description.constants.c0)binding(source);
        for(auto source:description.constants.c1)binding(source);
        binding(description.constants.final0);binding(description.constants.final1);
        key_|=1;texture_inputs_=CombinerTextureInputs(description_);
    }
    const PixelCombinerDescription& Description()const noexcept{return description_;}
    uint64_t Key()const noexcept{return key_;}
    uint8_t TextureInputs()const noexcept{return texture_inputs_;}
};
inline std::shared_ptr<const PixelCombinerProgram> CreateNativePixelCombiner(PixelCombinerDescription description){return std::make_shared<const PixelCombinerProgram>(description);}
namespace pixel_detail {
inline std::string PFormat(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}
struct NativeCombinerEmitter {
    const PixelCombinerDescription& program;
    int stage = 0;
    std::string e, f;  // final combiner E F for EF_PROD
    bool clamp_sum = false, inv_v1 = false, inv_r0 = false;
    std::string code;

    std::string Var(CombinerRegister reg) {
        switch (reg) {
            case CombinerRegister::Zero: return "float4(0,0,0,0)";
            case CombinerRegister::Constant0: return PFormat("pc[%d]", stage == 8 ? 16 : (program.unique_constant0 ? stage * 2 : 0));
            case CombinerRegister::Constant1: return PFormat("pc[%d]", stage == 8 ? 17 : (program.unique_constant1 ? stage * 2 + 1 : 1));
            case CombinerRegister::Fog: return "fogin";
            case CombinerRegister::Diffuse: return "v0";
            case CombinerRegister::Specular: return "v1";
            case CombinerRegister::Texture0: return "t0";
            case CombinerRegister::Texture1: return "t1";
            case CombinerRegister::Texture2: return "t2";
            case CombinerRegister::Texture3: return "t3";
            case CombinerRegister::Temporary0: return "r0";
            case CombinerRegister::Temporary1: return "r1";
            case CombinerRegister::Sum:
                return PFormat("%s(float4(%s.rgb + %s.rgb, 0))", clamp_sum ? "saturate" : "", inv_v1 ? "(1 - v1)" : "v1",
                         inv_r0 ? "(1 - r0)" : "r0");
            case CombinerRegister::Product: return "float4(" + e + " * " + f + ", 0)";
            default: return "float4(0,0,0,0)";
        }
    }

    std::string Input(CombinerInput in, bool alpha) {
        std::string r = Var(in.reg);
        if (!alpha) r += in.alpha ? ".aaa" : ".rgb";
        else r += in.alpha ? ".a" : ".b";
        switch (in.mapping) {
            // PS_INPUTMAPPING
            case CombinerMapping::Positive: return "max(" + r + ", 0)";
            case CombinerMapping::Invert: return "(1 - saturate(" + r + "))";
            case CombinerMapping::Expand: return "(2 * max(" + r + ", 0) - 1)";
            case CombinerMapping::ExpandNegated: return "(-2 * max(" + r + ", 0) + 1)";
            case CombinerMapping::HalfBias: return "(max(" + r + ", 0) - 0.5)";
            case CombinerMapping::HalfBiasNegated: return "(-max(" + r + ", 0) + 0.5)";
            case CombinerMapping::Identity: return r;
            default: return "-" + r;
        }
    }

    static std::string Map(const std::string& v, CombinerScale m) {
        switch (m) {
            // PS_COMBINEROUTPUT bias and shift
            case CombinerScale::BiasHalf: return "(" + v + " - 0.5)";
            case CombinerScale::Double: return "(" + v + " * 2)";
            case CombinerScale::BiasHalfDouble: return "((" + v + " - 0.5) * 2)";
            case CombinerScale::Quadruple: return "(" + v + " * 4)";
            case CombinerScale::Half: return "(" + v + " / 2)";
            default: return v;
        }
    }

    static const char* Dest(CombinerDestination reg) {
        switch (reg) {
            case CombinerDestination::Diffuse: return "v0";
            case CombinerDestination::Specular: return "v1";
            case CombinerDestination::Texture0: return "t0";
            case CombinerDestination::Texture1: return "t1";
            case CombinerDestination::Texture2: return "t2";
            case CombinerDestination::Texture3: return "t3";
            case CombinerDestination::Temporary0: return "r0";
            case CombinerDestination::Temporary1: return "r1";
            default: return nullptr;
        }
    }

    // rgb and alpha halves read the registers before either writes, so the writes come back to the caller
    std::string Stage(const CombinerLane& lane, bool alpha, temp_recomp::XboxPixelArithmetic arithmetic) {
        const auto& a=lane.inputs[0];const auto& b=lane.inputs[1];const auto& c=lane.inputs[2];const auto& d=lane.inputs[3];
        auto ab_dst=lane.ab,cd_dst=lane.cd,sum_dst=lane.sum;
        const char* m = alpha ? "a" : "rgb";
        const char* T = alpha ? "float" : "float3";
        const char* n = alpha ? "a" : "c";
        std::string A = Input(a, alpha), B = Input(b, alpha), C = Input(c, alpha), D = Input(d, alpha);
        std::string ab = lane.dot_ab ? "dot(" + A + ", " + B + ")" : "(" + A + " * " + B + ")";
        std::string cd = lane.dot_cd ? "dot(" + C + ", " + D + ")" : "(" + C + " * " + D + ")";
        CombinerScale map = lane.mapping;
        code += PFormat("%s ab%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(ab, map).c_str());
        code += PFormat("%s cd%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(cd, map).c_str());
        std::string sum = lane.mux ? PFormat("((%s) ? (%s)%s : (%s)%s)",
                                       program.mux_high_bit ? "r0.a >= 0.5" : "(uint(r0.a * 255) & 1) == 1", T,
                                       cd.c_str(), T, ab.c_str())
                                   : "(" + ab + " + " + cd + ")";
        if (arithmetic == temp_recomp::XboxPixelArithmetic::ExplicitMultiplyAdd &&
            !alpha && !lane.mux && !lane.dot_ab && !lane.dot_cd &&
            lane.mapping == CombinerScale::Identity && Dest(sum_dst))
            sum = temp_recomp::XboxPixelMultiplyAdd(A, B, std::string_view(cd).substr(1, cd.size() - 2));
        code += PFormat("%s ms%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(sum, map).c_str());
        std::string post;
        if (const char* r = Dest(ab_dst)) {
            post += PFormat("%s.%s = ab%s;\n", r, m, n);
            if (!alpha && lane.ab_blue_alpha) post += PFormat("%s.a = abc.b;\n", r);
        }
        if (const char* r = Dest(cd_dst)) {
            post += PFormat("%s.%s = cd%s;\n", r, m, n);
            if (!alpha && lane.cd_blue_alpha) post += PFormat("%s.a = cdc.b;\n", r);
        }
        if (const char* r = Dest(sum_dst)) post += PFormat("%s.%s = ms%s;\n", r, m, n);
        return post;
    }
};
} // namespace pixel_detail
inline std::string NativePixelCombinerHlsl(
    const PixelCombinerProgram& compiled,
    temp_recomp::XboxPixelArithmetic arithmetic = temp_recomp::XboxPixelArithmetic::Legacy) {
    const auto& program=compiled.Description();std::string body;
        pixel_detail::NativeCombinerEmitter ps{program};
        uint32_t n = program.stage_count;
        for (uint32_t st = 0; st < n; st++) {
            ps.stage = int(st);
            ps.code += "{\n";
            std::string wc = ps.Stage(program.stages[st].rgb, false, arithmetic);
            std::string wa = ps.Stage(program.stages[st].alpha, true, arithmetic);
            ps.code += wc + wa + "}\n";
        }
        body += ps.code;
        if (program.final.enabled) {
            ps.stage = 8;
            ps.clamp_sum = program.final.clamp_sum;
            ps.inv_v1 = program.final.invert_specular;
            ps.inv_r0 = program.final.invert_temporary;
            ps.e = ps.Input(program.final.inputs[4], false);
            ps.f = ps.Input(program.final.inputs[5], false);
            std::string A = ps.Input(program.final.inputs[0], false), B = ps.Input(program.final.inputs[1], false),
                        C = ps.Input(program.final.inputs[2], false), D = ps.Input(program.final.inputs[3], false),
                        G = ps.Input(program.final.inputs[6], true);
            body += "float4 outc;\n";
            body += "outc.rgb = " + D + " + " + temp_recomp::XboxPixelFinalBlend(C, B, A, arithmetic) + ";\n";
            body += "outc.a = " + G + ";\n";
        } else {
            body += "float4 outc = float4(lerp(fogin.rgb, r0.rgb + ((misc.w == -2 || misc.w == -4) ? v1.rgb : 0), (misc.w == -1 || misc.w == -2) ? 1 : fogin.a), r0.a);\n";
        }
    return body;
}
} // namespace gpu
