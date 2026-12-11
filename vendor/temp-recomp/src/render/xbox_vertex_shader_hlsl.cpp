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
#include "xbox_vertex_shader_hlsl.h"
#include "xbox_vertex_constants.h"
#include "xbox_shader_hash.h"
#include "native_geometry/input.h"
#include "bounded_vertex_constants.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <optional>

namespace gpu {

namespace shader_source {

std::string F(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}

const char* kCommonHead = R"(
struct VOut {
    float4 pos : SV_Position;
    float4 d0 : COLOR0;
    float4 d1 : COLOR1;
    float4 b0 : COLOR2;
    float4 b1 : COLOR3;
    float4 tc0 : TEXCOORD0;
    float4 tc1 : TEXCOORD1;
    float4 tc2 : TEXCOORD2;
    float4 tc3 : TEXCOORD3;
    float fogamt : TEXCOORD4;
};
cbuffer VC : register(b0) { float4 c[192]; };
cbuffer DC : register(b1) {
    float4 surf;
    float4 fogp;
    float4 fogcolor;
    float4 misc;
    float4 pc[18];
    float4 tfactor;
    float4 texsize[4];
    float4 bumpmat[4];
    float4 bumplum[4];
    float4x4 wvp;
)";
const char* kCommonTail = R"(    float4 spread[4];
    float4x4 wv;
    float4x4 wvn;
    float4x4 tm[4];
    float4 mat[5];
    float4 amb;
    float4 lt[56];
};
)";

const ShaderHooks& Hooks() {
    static const ShaderHooks plain;
    return g_shader_hooks ? *g_shader_hooks : plain;
}

std::string Common(bool constant_eye) {
    auto text=kCommonHead + Hooks().Constants() + kCommonTail;
    if(constant_eye)text.insert(text.rfind("};"),"    float4 native_eye;\n");
    return text;
}

// vertex programs

const char* kVsHelpers = R"(
float4 mac_mul(float4 a, float4 b) { return (a == 0 || b == 0) ? (float4)0 : a * b; }
int mac_arl(float v) { return (int)floor(v + 1e-3); }
// magnitude clamped between 1 / 2^64 and 2^64, sign kept
float magclamp(float v) { float m = clamp(abs(v), 5.42101e-20, 1.84467e+19); return v < 0 ? -m : m; }
float4 ilu_rcp(float v) { return (1.0 / v).xxxx; }
float4 ilu_rcc(float v) { return magclamp(1.0 / v).xxxx; }
float4 ilu_rsq(float v) { return v == 0 ? (1.#INF).xxxx : (rsqrt(abs(v))).xxxx; }
// 2^floor(v), fraction, 2^v
float4 ilu_exp(float v) {
    float whole = floor(v);
    return float4(exp2(whole), v - whole, exp2(v), 1);
}
// exponent, mantissa, log2 of |v|; zero logs to negative infinity
float4 ilu_log(float v) {
    float mag = abs(v), l2 = log2(mag), ex = floor(l2);
    return mag == 0 ? float4(-1.#INF, 1, -1.#INF, 1) : float4(ex, mag / exp2(ex), l2, 1);
}
// power clamped to 128 less 1/256
float4 ilu_lit(float4 s) {
    const float cap = 127.99609375;
    float diffuse = max(s.x, 0);
    float spec = exp2(clamp(s.w, -cap, cap) * log2(max(s.y, 0)));
    return float4(1, diffuse, diffuse > 0 ? spec : 0, 1);
}
float fogfactor(float d) {
    // A single initialized return avoids FXC X4000 on the nested early-return
    // form. Warning-bearing shaders cannot enter the persistent bytecode cache.
    float result = 1;
    if (fogp.w < 0) {
        uint curve = uint(-fogp.w) & 7;
        bool specialOne = curve == 1 || curve == 2 || curve == 4;
        // Exact IEEE-754 infinity test, including either sign. Unlike isinf,
        // this also remains warning-free when a shader has a constant distance.
        if ((asuint(d) & 0x7fffffffu) == 0x7f800000u) {
            result = specialOne ? 1 : 0;
        } else {
            precise float scaled = d * fogp.y;
            precise float value;
            if (curve == 1 || curve == 4) {
                value = fogp.x + scaled;
                value = value - 1;
            } else {
                float power = (curve == 2 || curve == 5) ? scaled * 16 : -(scaled * scaled) * 32;
                value = fogp.x + exp2(power);
                value = value - 1.5;
            }
            if (curve >= 4) value = abs(value);
            result = isnan(value) ? (specialOne ? 1 : 0) : clamp(value, -3.402823466e+38, 3.402823466e+38);
        }
    } else if (fogp.w == 3) result = (fogp.y - d) / (fogp.y - fogp.x);
    else if (fogp.w == 1) result = exp(-d * fogp.z);
    else if (fogp.w == 2) result = exp(-(d * fogp.z) * (d * fogp.z));
    return result;
}
)";

// Source token decoding is isolated in xdk/vertex_program_source.h.

// Native instruction lane and output names.
namespace {
const char* kNativeMask[16]={"","x","y","xy","z","xz","yz","xyz","w","xw","yw","xyw","zw","xzw","yzw","xyzw"};
const char* kNativeOutput[]={"","oPos","oD0","oD1","oB0","oB1","oFog","oPts","oT0","oT1","oT2","oT3"};

std::string NativeSrc(const VertexOperand& o, uint16_t regs, const VertexConstantLayout* layout,
                      unsigned relative_shift) {
    std::string base;
    switch(o.kind){
        case VertexOperandKind::Temporary:base=F("R%u",o.index);break;
        case VertexOperandKind::Position:base="oPos";break;
        case VertexOperandKind::Input:base=(regs>>o.index)&1?F("i.v%u",o.index):(o.index==3?"float4(1,1,1,1)":"float4(0,0,0,1)");break;
        case VertexOperandKind::Constant:
            // FXC compiles the lower check faster as a select. Bound the
            // same signed address sum to the full Xbox constant bank.
            if (!o.relative) {
                base = F("c[%u]", layout ? layout->Map(o.index) : unsigned(o.index));
            } else if (relative_shift) {
                // Keep the original Xbox clamp before translating the tail.
                base = F("c[(((a0 + %u) < 0 ? 0 : min((a0 + %u), 191))) - %u]",
                         o.index, o.index, relative_shift);
            } else {
                base = F("c[((a0 + %u) < 0 ? 0 : min((a0 + %u), 191))]", o.index, o.index);
            }
            break;
    }
    const char* xyzw="xyzw";
    return F("(%s(%s).%c%c%c%c)",o.negate?"-":"",base.c_str(),xyzw[o.lanes[0]],xyzw[o.lanes[1]],xyzw[o.lanes[2]],xyzw[o.lanes[3]]);
}

} // namespace

void ValidateInstruction(const VertexInstruction& i){
    auto operand=[](const VertexOperand& o){
        if(uint8_t(o.kind)>uint8_t(VertexOperandKind::Position))return false;
        if((o.kind==VertexOperandKind::Input||o.kind==VertexOperandKind::Temporary)&&o.index>15)return false;
        for(auto lane:o.lanes)if(lane>3)return false;
        return true;
    };
    // Constants retain the source API's uint8 index domain. Native producers
    // must bind valid constants (0..191); compilation reports invalid reads.
    if(uint8_t(i.vector)>uint8_t(VertexVectorOp::Zero)||uint8_t(i.scalar)>uint8_t(VertexScalarOp::Lit)||
       uint8_t(i.output)>uint8_t(VertexOutput::Tex3)||i.output_mask>15||
       i.vector_write.mask>15||i.scalar_write.mask>15||i.vector_write.temporary>12||i.scalar_write.temporary>12||
       !operand(i.a)||!operand(i.b)||!operand(i.c))throw std::invalid_argument("Invalid native vertex instruction");
}

// MAC opcodes from 1: mov mul add mad dp3 dph dp4 dst min max slt sge arl
namespace {
std::string MacExpr(uint32_t op, const std::string& a, const std::string& b, const std::string& c) {
    switch (op) {
        case 1: return a;
        case 2: return "mac_mul(" + a + ", " + b + ")";
        case 3: return "(" + a + " + " + c + ")";
        case 4: return "(mac_mul(" + a + ", " + b + ") + " + c + ")";
        case 5: return "dot(" + a + ".xyz, " + b + ".xyz).xxxx";
        case 6: return "dot(float4(" + a + ".xyz, 1), " + b + ").xxxx";
        case 7: return "dot(" + a + ", " + b + ").xxxx";
        case 8: return "float4(1, " + a + ".y * " + b + ".y, " + a + ".z, " + b + ".w)";
        case 9: return "min(" + a + ", " + b + ")";
        case 10: return "max(" + a + ", " + b + ")";
        case 11: return "(float4)(" + a + " < " + b + ")";
        case 12: return "(float4)(" + a + " >= " + b + ")";
        case 13: return a;
        default: return "(float4)0";
    }
}

// ILU opcodes from 1: mov rcp rcc rsq exp log lit
std::string IluExpr(uint32_t op, const std::string& c) {
    switch (op) {
        case 1: return c;
        case 2: return "ilu_rcp(" + c + ".x)";
        case 3: return "ilu_rcc(" + c + ".x)";
        case 4: return "ilu_rsq(" + c + ".x)";
        case 5: return "ilu_exp(" + c + ".x)";
        case 6: return "ilu_log(" + c + ".x)";
        case 7: return "ilu_lit(" + c + ")";
        default: return "(float4)0";
    }
}

std::string RegDest(uint32_t r) { return r == 12 ? "oPos" : F("R%u", r); }

std::string VsInputStruct(uint16_t regs) {
    std::string s = "struct VIn {\n";
    for (int r = 0; r < 16; r++)
        if ((regs >> r) & 1) s += F("    float4 v%d : ATTR%d;\n", r, r);
    if (!regs) s += "    uint id : SV_VertexID;\n";
    return s + "};\n";
}

// the input struct and the head of main: elements read raw are finished into float4 i.vN first
} // namespace

std::string VsInputs(uint16_t regs, uint64_t decode) {
    if (!decode) return VsInputStruct(regs) + "VOut main(VIn i) {\n";
    std::string raw = "struct VRaw {\n", in = "struct VIn {\n", body;
    bool packed = false;
    for (int r = 0; r < 16; r++) {
        if (!((regs >> r) & 1)) continue;
        uint32_t d = uint32_t(decode >> (r * 4)) & 15;
        const char* type = d == kDecodeInt || d == kDecodeIntW1 ? "int4" : d == kDecodePacked ? "uint" : "float4";
        raw += F("    %s v%d : ATTR%d;\n", type, r, r);
        in += F("    float4 v%d;\n", r);
        packed |= d == kDecodePacked;
        switch (d) {
            case kDecodeW1: body += F("    i.v%d = float4(ri.v%d.xyz, 1);\n", r, r); break;
            case kDecodeInt: body += F("    i.v%d = float4(ri.v%d);\n", r, r); break;
            case kDecodeIntW1: body += F("    i.v%d = float4(float3(ri.v%d.xyz), 1);\n", r, r); break;
            case kDecodePacked: body += F("    i.v%d = UnpackNp3(ri.v%d);\n", r, r); break;
            case kDecodeFloat2H: body += F("    i.v%d = float4(ri.v%d.xy, 0, ri.v%d.z);\n", r, r, r); break;
            default: body += F("    i.v%d = ri.v%d;\n", r, r); break;
        }
    }
    std::string s = raw + "};\n" + in + "};\n";
    if (packed)
        s += "float4 UnpackNp3(uint u) {\n"
             "    int3 v = int3(int(u << 21) >> 21, int(u << 10) >> 21, int(u) >> 22);\n"
             "    return float4(max(float3(v) / float3(1023, 1023, 511), -1), 1);\n"
             "}\n";
    return s + "VOut main(VRaw ri) {\n    VIn i;\n" + body;
}

const char* kVsEpilogue = R"(
    VOut o;
    precise float4 p = oPos;
    p.w = magclamp(p.w);
    // The console rasterizes screen positions with four fractional bits. Its
    // screen-space offset (0.5 plus a 1/32 rounding bias) relies on that
    // truncation to put an edge at x = 0 on the first pixel center; D3D12's
    // finer grid would leave the first column and row uncovered.
    p.xy = floor(p.xy * 16) / 16;
    precise float4 q;
    // full screen passes drawn half a pixel up-left for the console's integer pixel centers stop half a pixel short
    // of the far edges on D3D12's, which upscaled leaves the last host columns and rows undrawn
    if (abs(p.x - (surf.x - 0.5)) < 1e-3) p.x = surf.x;
    if (abs(p.y - (surf.y - 0.5)) < 1e-3) p.y = surf.y;
    // an edge the screen origin puts on the first console pixel center covers that whole pixel. Upscaled, the host
    // columns and rows before it would stay undrawn: start on the first host center, the same place at console size
    float first = surf.w;
    if (abs(p.x - 0.5) < 1e-3) p.x = first;
    if (abs(p.y - 0.5) < 1e-3) p.y = first;
    q.x = p.x * 2 / surf.x - 1;
    q.y = 1 - p.y * 2 / surf.y;
    q.z = p.z * surf.z;
    q.xyz *= p.w;
    q.w = p.w;
    o.pos = q;
    o.d0 = saturate(oD0);
    o.d1 = saturate(oD1);
    o.b0 = saturate(oB0);
    o.b1 = saturate(oB1);
    o.tc0 = oT0;
    o.tc1 = oT1;
    o.tc2 = oT2;
    o.tc3 = oT3;
    o.fogamt = fogfactor(oFog.x);
    return o;
}
)";

const char* kVsPrologue = R"(
    int a0 = 0;
    // precise: EQUAL depth passes need bit exact positions
    precise float4 R0 = 0, R1 = 0, R2 = 0, R3 = 0, R4 = 0, R5 = 0, R6 = 0, R7 = 0, R8 = 0, R9 = 0, R10 = 0, R11 = 0;
    precise float4 oPos = 0;
    float4 oD0 = float4(0, 0, 0, 1), oD1 = 0, oB0 = float4(0, 0, 0, 1), oB1 = 0, oFog = 0, oPts = 1;
    float4 oT0 = float4(0, 0, 0, 1), oT1 = float4(0, 0, 0, 1), oT2 = float4(0, 0, 0, 1), oT3 = float4(0, 0, 0, 1);
)";

} // namespace shader_source

std::string ShaderHooks::Constants() const { return "    float4 ext;\n"; }

std::string ShaderHooks::Shadow() const {
    return R"(// the sampler compares, a linear filter blends the four results like the console does
float4 shadow(Texture2D<float> t, SamplerComparisonState s, float2 uv, float z, int fmt, float2 px, float2 size) {
    float mx = fmt == 2 ? 65535.0 : 16777215.0;
    return t.SampleCmpLevelZero(s, uv, clamp(z, 0, mx) / mx).xxxx;
}
)";
}

std::string ShaderHooks::Output() const { return "outc.rgb = saturate(outc.rgb);\n"; }

static std::string EmitVertexProgram(const VertexInstructionReader& program, uint16_t regs, uint64_t decode,
                                     const VertexConstantLayout* layout = nullptr, unsigned relative_shift = 0) {
    using namespace shader_source;
    std::string s=Common();s+=kVsHelpers;s+=VsInputs(regs,decode);s+=kVsPrologue;
    const size_t count=program.Size();
    for(size_t n=0;n<count;++n){
        const VertexInstruction i=program.Read(n);ValidateInstruction(i);
        const uint32_t mac=uint32_t(i.vector),ilu=uint32_t(i.scalar);
        if(mac||ilu){
            const auto used = UsedVertexOperands(i);
            const auto a = used.a ? NativeSrc(i.a, regs, layout, relative_shift) : std::string{};
            const auto b = used.b ? NativeSrc(i.b, regs, layout, relative_shift) : std::string{};
            const auto c = used.c ? NativeSrc(i.c, regs, layout, relative_shift) : std::string{};
            s+="    {\n";
            if(mac)s+="        precise float4 mr = "+MacExpr(mac,a,b,c)+";\n";
            if(ilu)s+="        precise float4 ir = "+IluExpr(ilu,c)+";\n";
            if(i.vector==VertexVectorOp::AddressFloor)s+="        a0 = mac_arl(mr.x);\n";
            else if(i.vector_write.mask)s+=F("        %s.%s = mr.%s;\n",RegDest(i.vector_write.temporary).c_str(),kNativeMask[i.vector_write.mask],kNativeMask[i.vector_write.mask]);
            if(i.scalar_write.mask)s+=F("        %s.%s = ir.%s;\n",RegDest(i.scalar_write.temporary).c_str(),kNativeMask[i.scalar_write.mask],kNativeMask[i.scalar_write.mask]);
            if(i.output!=VertexOutput::None&&i.output_mask){
                const char* mask=kNativeMask[i.output_mask];
                s+=F("        %s.%s = %s.%s;\n",kNativeOutput[uint8_t(i.output)],mask,i.output_scalar?"ir":"mr",mask);
            }
            s+="    }\n";
        }
        if(i.end)break;
    }
    return s+kVsEpilogue;
}

std::string VertexProgramHlsl(const VertexInstructionReader& program, uint16_t regs, uint64_t decode) {
    return EmitVertexProgram(program, regs, decode);
}

std::string BoundedVertexProgramHlsl(const VertexInstructionReader& program, const BoundedVertexConstants& bank,
                                     uint16_t regs, uint64_t decode, bool canonical) {
    if (g_shader_hooks || !bank.Matches(program))
        throw std::invalid_argument("Invalid bounded vertex constant layout");
    if (canonical) TrimVertexInputSignature(program, regs, decode);
    const auto& layout = bank.Layout();
    auto source = EmitVertexProgram(program, regs, decode, &layout, bank.Tail() - layout.Map(bank.Tail()));
    const std::string declaration = "float4 c[192]";
    const auto at = source.find(declaration);
    if (at == source.npos || source.find(declaration, at + declaration.size()) != source.npos)
        throw std::logic_error("Native constant declaration missing or ambiguous");
    source.replace(at, declaration.size(), "float4 c[" + std::to_string(layout.Vectors()) + "]");
    return source;
}

std::string PackedVertexProgramHlsl(const VertexInstructionReader&program,const VertexConstantLayout&layout,
                                   uint16_t regs,uint64_t decode,bool canonical){
    if(!layout.Packed())return canonical?CanonicalVertexProgramHlsl(program,regs,decode):VertexProgramHlsl(program,regs,decode);
    VertexConstantReads actual;
    if(g_shader_hooks||!VertexConstantUsage(program,actual)||actual!=layout.Reads())
        throw std::invalid_argument("Native constant layout does not match the unextended program");
    class Remapped final:public VertexInstructionReader{
        const VertexInstructionReader&source_;const VertexConstantLayout&layout_;
    public:
        Remapped(const VertexInstructionReader&s,const VertexConstantLayout&l):source_(s),layout_(l){}
        size_t Size()const override{return source_.Size();}
        VertexInstruction Read(size_t n)const override{
            auto i=source_.Read(n);
            // Inactive operands can refer outside the packed constant layout.
            for(auto*o:{&i.a,&i.b,&i.c})if(o->kind==VertexOperandKind::Constant){
                if(layout_.Reads().Contains(o->index))o->index=uint8_t(layout_.Map(o->index));
                else o->index=0;
            }
            return i;
        }
    } remapped(program,layout);
    // The layout changes constant indices only. Compute the input signature on
    // the original reader so this pass does not remap constants it never uses.
    if (canonical) TrimVertexInputSignature(program, regs, decode);
    auto source = VertexProgramHlsl(remapped, regs, decode);
    const std::string bank="float4 c[192]";const auto at=source.find(bank);
    if(at==source.npos||source.find(bank,at+bank.size())!=source.npos)throw std::logic_error("Native constant declaration missing or ambiguous");
    source.replace(at,bank.size(),"float4 c["+std::to_string(std::max(1u,layout.Vectors()))+"]");
    return source;
}


uint64_t Hash(const void* p, size_t n, uint64_t h) {
    return shader_hash_detail::HashBytes(p, n, h);
}

namespace {
void ValidateOwnedVertexProgram(std::span<const VertexInstruction> instructions){
    if(instructions.empty())throw std::invalid_argument("Empty native vertex program");
    for(const auto& i:instructions){
        shader_source::ValidateInstruction(i);
        for(const auto* o:{&i.a,&i.b,&i.c}){
            if((o->kind==VertexOperandKind::Temporary&&o->index>11)||
               (o->kind==VertexOperandKind::Constant&&o->index>191))
                throw std::invalid_argument("Undeclared native vertex register");
        }
        if((i.vector_write.mask&&(i.vector==VertexVectorOp::None||i.vector==VertexVectorOp::AddressFloor))||
           (i.scalar_write.mask&&i.scalar==VertexScalarOp::None)||
           (i.output!=VertexOutput::None&&i.output_mask&&
             (i.output_scalar?i.scalar==VertexScalarOp::None:(i.vector==VertexVectorOp::None||i.vector==VertexVectorOp::AddressFloor))))
            throw std::invalid_argument("Native vertex result has no producing operation");
        if(i.end)break;
    }
}
class OwnedVertexProgram final:public VertexProgram {
    std::vector<VertexInstruction> instructions_;
    mutable std::atomic<uint64_t> key_{0};
    mutable std::optional<VertexConstantLayout> constants_;
    mutable std::once_flag constants_once_;
    size_t end_prefix_=0;
    uint16_t inputs_=0;bool inputs_known_=false;
public:
    explicit OwnedVertexProgram(std::vector<VertexInstruction>&& instructions):instructions_(std::move(instructions)){
        inputs_known_=VertexInputUsage(VertexInstructionSpan(instructions_),inputs_);
        for(size_t n=0;n<instructions_.size();++n)if(instructions_[n].end){end_prefix_=n+1;break;}
        if(end_prefix_)constants_.emplace(VertexInstructionSpan(instructions_));
    }
    size_t Size()const override{return instructions_.size();}
    VertexInstruction Read(size_t n)const override{return instructions_[n];}
    uint64_t Key()const override{
        if(const auto retained=key_.load(std::memory_order_relaxed))return retained;
        // Uploaded fragments may only supply instructions to a composed program.
        // Hash on first actual use;immutable inputs give every concurrent reader
        // the same key. Relaxed publication stores only this independent value.
        uint64_t key;
        // Hash individual semantic fields, not padding, allocation addresses or
        // source encodings. Native/source key domains are separate.
        key=Hash("native-vertex-program-v1",24);
        auto byte=[&](uint8_t v){key=Hash(&v,1,key);};
        for(const auto& i:instructions_){
            byte(uint8_t(i.vector));byte(uint8_t(i.scalar));
            for(const auto* o:{&i.a,&i.b,&i.c}){byte(uint8_t(o->kind));byte(o->index);for(auto lane:o->lanes)byte(lane);byte(o->negate);byte(o->relative);}
            byte(i.vector_write.temporary);byte(i.vector_write.mask);byte(i.scalar_write.temporary);byte(i.scalar_write.mask);
            byte(uint8_t(i.output));byte(i.output_mask);byte(i.output_scalar);byte(i.end);if(i.end)break;
        }
        key|=1;
        key_.store(key,std::memory_order_relaxed);return key;
    }
    const VertexConstantLayout* ConstantLayout()const override{
        // Fragment uploads often never render independently. Construct exactly
        // the same immutable layout only for consumers that actually need it.
        // call_once retries failed allocation and safely publishes to all readers.
        if(!end_prefix_)std::call_once(constants_once_,[this]{constants_.emplace(VertexInstructionSpan(instructions_));});
        return &*constants_;
    }
    bool EndPrefix(size_t&prefix)const noexcept override{prefix=end_prefix_;return true;}
    bool InputUsage(uint16_t&output)const noexcept override{
        if(!inputs_known_)return false;output=inputs_;return true;
    }
};
}
std::shared_ptr<const VertexProgram> CreateNativeVertexProgram(std::span<const VertexInstruction> instructions){
    ValidateOwnedVertexProgram(instructions);
    return std::make_shared<OwnedVertexProgram>(std::vector<VertexInstruction>(instructions.begin(),instructions.end()));
}
std::shared_ptr<const VertexProgram> CreateNativeVertexProgram(std::vector<VertexInstruction>&& instructions){
    ValidateOwnedVertexProgram(instructions);
    return std::make_shared<OwnedVertexProgram>(std::move(instructions));
}

} // namespace gpu
