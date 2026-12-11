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
#include "xbox_pixel_shader_hlsl.h"
#include "native_image_format.h"
#include "xbox_shader_hash.h"
#include "xbox_vertex_shader_hlsl.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace gpu {

using namespace shader_source;

namespace {

// combiners

struct In {
    uint32_t reg, chan, mod;
};
In ParseIn(uint32_t v) { return {v & 0xF, v & 0x10, v & 0xE0}; }

struct Ps {
    const PixelKey& k;
    int stage = 0;
    std::string e, f;  // final combiner E F for EF_PROD
    bool clamp_sum = false, inv_v1 = false, inv_r0 = false;
    std::string code;

    std::string Var(uint32_t reg) {
        uint32_t flags = k.count >> 8;  // PS_COMBINERCOUNT flags: 0x10 unique C0 per stage, 0x100 unique C1
        switch (reg) {
            case 0: return "float4(0,0,0,0)";
            case 1: return F("pc[%d]", stage == 8 ? 16 : ((flags & 0x10) ? stage * 2 : 0));
            case 2: return F("pc[%d]", stage == 8 ? 17 : ((flags & 0x100) ? stage * 2 + 1 : 1));
            case 3: return "fogin";
            case 4: return "v0";
            case 5: return "v1";
            case 8: return "t0";
            case 9: return "t1";
            case 10: return "t2";
            case 11: return "t3";
            case 12: return "r0";
            case 13: return "r1";
            case 14:
                return F("%s(float4(%s.rgb + %s.rgb, 0))", clamp_sum ? "saturate" : "", inv_v1 ? "(1 - v1)" : "v1",
                         inv_r0 ? "(1 - r0)" : "r0");
            case 15: return "float4(" + e + " * " + f + ", 0)";
            default: return "float4(0,0,0,0)";
        }
    }

    std::string Input(In in, bool alpha) {
        std::string r = Var(in.reg);
        if (!alpha) r += in.chan ? ".aaa" : ".rgb";
        else r += in.chan ? ".a" : ".b";
        switch (in.mod) {
            // PS_INPUTMAPPING
            case 0x00: return "max(" + r + ", 0)";
            case 0x20: return "(1 - saturate(" + r + "))";
            case 0x40: return "(2 * max(" + r + ", 0) - 1)";
            case 0x60: return "(-2 * max(" + r + ", 0) + 1)";
            case 0x80: return "(max(" + r + ", 0) - 0.5)";
            case 0xA0: return "(-max(" + r + ", 0) + 0.5)";
            case 0xC0: return r;
            default: return "-" + r;
        }
    }

    static std::string Map(const std::string& v, uint32_t m) {
        switch (m) {
            // PS_COMBINEROUTPUT bias and shift
            case 0x08: return "(" + v + " - 0.5)";
            case 0x10: return "(" + v + " * 2)";
            case 0x18: return "((" + v + " - 0.5) * 2)";
            case 0x20: return "(" + v + " * 4)";
            case 0x30: return "(" + v + " / 2)";
            default: return v;
        }
    }

    static const char* Dest(uint32_t reg) {
        switch (reg) {
            case 4: return "v0";
            case 5: return "v1";
            case 8: return "t0";
            case 9: return "t1";
            case 10: return "t2";
            case 11: return "t3";
            case 12: return "r0";
            case 13: return "r1";
            default: return nullptr;
        }
    }

    // rgb and alpha halves read the registers before either writes, so the writes come back to the caller
    std::string Stage(uint32_t inputs, uint32_t output, bool alpha,
                      temp_recomp::XboxPixelArithmetic arithmetic = temp_recomp::XboxPixelArithmetic::Legacy) {
        In d = ParseIn(inputs & 0xFF), c = ParseIn((inputs >> 8) & 0xFF), b = ParseIn((inputs >> 16) & 0xFF),
           a = ParseIn(inputs >> 24);
        // fl: 1 cd dot, 2 ab dot, 4 mux, 0x38 mapping, 0x40 and 0x80 blue to alpha
        uint32_t cd_dst = output & 0xF, ab_dst = (output >> 4) & 0xF, sum_dst = (output >> 8) & 0xF, fl = output >> 12;
        const char* m = alpha ? "a" : "rgb";
        const char* T = alpha ? "float" : "float3";
        const char* n = alpha ? "a" : "c";
        std::string A = Input(a, alpha), B = Input(b, alpha), C = Input(c, alpha), D = Input(d, alpha);
        std::string ab = (fl & 2) ? "dot(" + A + ", " + B + ")" : "(" + A + " * " + B + ")";
        std::string cd = (fl & 1) ? "dot(" + C + ", " + D + ")" : "(" + C + " * " + D + ")";
        uint32_t map = fl & 0x38;
        code += F("%s ab%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(ab, map).c_str());
        code += F("%s cd%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(cd, map).c_str());
        std::string sum = (fl & 4) ? F("((%s) ? (%s)%s : (%s)%s)",
                                       ((k.count >> 8) & 1) ? "r0.a >= 0.5" : "(uint(r0.a * 255) & 1) == 1", T,
                                       cd.c_str(), T, ab.c_str())
                                   : "(" + ab + " + " + cd + ")";
        if (arithmetic == temp_recomp::XboxPixelArithmetic::ExplicitMultiplyAdd &&
            !alpha && !(fl & 7) && (map == 0 || map == 0x28 || map == 0x38) && Dest(sum_dst))
            sum = temp_recomp::XboxPixelMultiplyAdd(A, B, std::string_view(cd).substr(1, cd.size() - 2));
        code += F("%s ms%s = clamp((%s)%s, -1, 1);\n", T, n, T, Map(sum, map).c_str());
        std::string post;
        if (const char* r = Dest(ab_dst)) {
            post += F("%s.%s = ab%s;\n", r, m, n);
            if (!alpha && (fl & 0x80)) post += F("%s.a = abc.b;\n", r);
        }
        if (const char* r = Dest(cd_dst)) {
            post += F("%s.%s = cd%s;\n", r, m, n);
            if (!alpha && (fl & 0x40)) post += F("%s.a = cdc.b;\n", r);
        }
        if (const char* r = Dest(sum_dst)) post += F("%s.%s = ms%s;\n", r, m, n);
        return post;
    }
};

// The channels a texture has signed, read back from what its image stores
bool ReadsSigned(const PixelKey& k, uint32_t stage, uint32_t channels) {
    return ((k.tex[stage & 3].rect >> kTexSignedShift) & channels) == channels;
}
std::string SignedSample(const TexInfo& t, const std::string& sample) {
    const uint32_t channels = t.rect >> kTexSignedShift;
    if (!channels) return sample;
    auto has = [&](uint32_t bit) { return channels & bit ? "true" : "false"; };
    return F("signedtex(%s, bool4(%s, %s, %s, %s), %s)", sample.c_str(), has(ImageSignedRed), has(ImageSignedGreen),
             has(ImageSignedBlue), has(ImageSignedAlpha), t.rect & kTexSignedRaw ? "0, 256" : "128, 128");
}
constexpr uint32_t kSignedRgb = ImageSignedRed | ImageSignedGreen | ImageSignedBlue;

// a dot stage's operand: the source stage's rgb, raw or read back as signed bytes
std::string DotInput(uint32_t map, uint32_t src) {
    switch (map) {
        case 1: return F("sbyte(t%u.rgb, 128, 128, 127)", src);        // offset by 128
        case 2: return F("sbyte(t%u.rgb, -0.5, 255.5, 127.5)", src);  // two's complement, (2b + 1) / 255
        case 3: return F("sbyte(t%u.rgb, 0, 256, 127)", src);         // two's complement
        default: return F("t%u.rgb", src);
    }
}

// texture shader stage i, per its mode
std::string SampleTexture2D(const TexInfo& texture, int stage, const std::string& uv) {
    if (texture.flags & (kTexQuincunx | kTexGaussian)) return F("sample_blurred%d(%s)", stage, uv.c_str());
    if (texture.flags & (kTexClampWithBorderU | kTexClampWithBorderV))
        return F("sample_clamped%d(%s)", stage, uv.c_str());
    if (texture.flags & kTexArraySlice)
        return F("tex%d.Sample(smp%d, float3(%s, 0.0))", stage, stage, uv.c_str());
    return F("tex%d.Sample(smp%d, %s)", stage, stage, uv.c_str());
}

std::string TextureCoordinateSuffix(const TexInfo& t, int stage) {
    if (t.shadow == kF24ShadowDepth)
        return F(" * texsize[%d].xy + texsize[%d].zw", stage, stage);
    return (t.rect & kTexRect ? F(" / texsize[%d].xy", stage) : "") + F(" + texsize[%d].zw", stage);
}

std::string TexFetch(const PixelKey& k, int i) {
    uint32_t mode = (k.tex_modes >> (i * 5)) & 0x1F;
    const TexInfo& t = k.tex[i];
    uint32_t in = i == 1 ? 0 : i == 2 ? (k.input_texture >> 16) & 0xF : (k.input_texture >> 20) & 0xF;
    uint32_t dm = i == 0 ? 0 : (k.dot_mapping >> ((i - 1) * 4)) & 0xF;
    const std::string tc = F("tc%d", i);
    const char* q = tc.c_str();
    std::string norm = TextureCoordinateSuffix(t, i);
    auto put = [&](const std::string& v) { return F("float4 t%d = %s;\n", i, v.c_str()); };
    // dpN, or dpNn for stage N + 1's product taken early
    auto dp = [&](int n, int coord, uint32_t map, uint32_t src) {
        return F("float dp%d%s = dot(tc%d.xyz, %s);\n", n, coord == n ? "" : "n", coord, DotInput(ReadsSigned(k, src, kSignedRgb) ? 0 : map, src).c_str());
    };
    auto tex2d = [&](const std::string& uv) {
        if (t.flags & kTexWide) return F("spreadtap(tex%d, smp%d, %s, spread[%d], %s)", i, i, uv.c_str(), i, Hooks().ReadScale(t).c_str());
        return SampleTexture2D(t, i, uv);
    };
    auto cube = [&](const std::string& dir) {
        std::string c = Hooks().Cube(t, i, dir);
        return c.empty() ? F("tex%d.Sample(smp%d, %s)", i, i, dir.c_str()) : c;
    };
    auto sample2_stored = [&](const std::string& uv) {
        if (t.kind == kTex2D) return tex2d(F("(%s)%s", uv.c_str(), norm.c_str()));
        if (t.kind == kTexCube) return cube("float3(" + uv + ", 1)");
        if (t.kind == kTex3D) return F("tex%d.Sample(smp%d, float3(%s, 0))", i, i, uv.c_str());
        return std::string("float4(0,0,0,1)");
    };
    auto sample2 = [&](const std::string& uv) { return SignedSample(t, sample2_stored(uv)); };
    auto sample3_stored = [&](const std::string& uvw) {
        if (t.kind == kTex2D) return tex2d(F("(%s).xy%s", uvw.c_str(), norm.c_str()));
        if (t.kind == kTexCube) return cube(uvw);
        if (t.kind == kTex3D) return F("tex%d.Sample(smp%d, %s)", i, i, uvw.c_str());
        return std::string("float4(0,0,0,1)");
    };
    auto sample3 = [&](const std::string& uvw) { return SignedSample(t, sample3_stored(uvw)); };
    auto depth = [&](const std::string& ref) {
        return put(F("%s(tex%d, smp%d, (%s.xy / %s.w)%s, %s, %d, i.pos.xy, texsize[%d].xy)",
                     t.shadow == kF24ShadowDepth ? "shadow_f24" : "shadow", i, i, q, q, norm.c_str(), ref.c_str(),
                     t.shadow, i));
    };
    std::string s;
    switch (mode) {
        // PS_TEXTUREMODES: 1 project2d, 2 project3d, 3 cubemap, 4 passthru, 5 clipplane, 6 and 7 bumpenvmap, 9 dot_st, 0xA dot_zw, 0xD dot_str_3d, 0xE dot_str_cube, 0xF dpndnt_ar, 0x10 dpndnt_gb, 0x11 dotproduct
        case 0: return put("float4(0,0,0,1)");
        case 1: return t.shadow ? depth("0") : put(sample2(F("%s.xy / %s.w", q, q)));
        case 2: return t.shadow ? depth(F("%s.z / %s.w", q, q)) : put(sample3(F("%s.xyz / %s.w", q, q)));
        case 3: return put(sample3(tc + ".xyz"));
        case 4: return put(tc);
        case 5:  // clip plane: a set compare_mode bit kills at >= 0, a clear one below 0
            s = put("0");
            for (int j = 0; j < 4; j++) s += F("if (%s.%c %s 0) discard;\n", q, "xyzw"[j], ((k.compare_mode >> (i * 4 + j)) & 1) ? ">=" : "<");
            return s;
        case 6:
        case 7:  // bump env map: signed du dv through the 2x2 matrix, 7 scales by luminance
            s = ReadsSigned(k, in, ImageSignedBlue | ImageSignedGreen) ? F("float2 duv%d = t%u.bg;\n", i, in)
                                                                             : F("float2 duv%d = sbyte(t%u.bgr, 0, 256, 127).xy;\n", i, in);
            s += put(sample2(F("%s.xy + float2(dot(bumpmat[%d].xz, duv%d), dot(bumpmat[%d].yw, duv%d))", q, i, i, i, i)));
            if (mode == 7) s += F("t%d *= bumplum[%d].x * t%u.r + bumplum[%d].y;\n", i, i, in, i);
            return s;
        case 9: return dp(i, i, dm, in) + put(sample2(F("float2(dp%d, dp%d)", i - 1, i)));
        case 0xA:
        case 0x11: return dp(i, i, dm, in) + put("0");
        case 0xB:  // reflect diffuse at stage 2: stage 3's product early for the normal
            s = dp(i, i, dm, in) + dp(i, i + 1, (k.dot_mapping >> 8) & 0xF, (k.input_texture >> 20) & 0xF);
            return s + put(sample3(F("float3(dp%d, dp%d, dp%dn)", i - 1, i, i)));
        case 0xC:  // reflect specular at stage 3: eye from the three w
            s = dp(i, i, dm, in);
            s += F("float3 nrm%d = float3(dp%d, dp%d, dp%d), eye%d = float3(tc%d.w, tc%d.w, tc%d.w);\n", i, i - 2, i - 1, i, i, i - 2,
                   i - 1, i);
            s += F("float3 refl%d = 2 * nrm%d * dot(nrm%d, eye%d) / dot(nrm%d, nrm%d) - eye%d;\n", i, i, i, i, i, i, i);
            return s + put(sample3(F("refl%d", i)));
        case 0xD:
        case 0xE: return dp(i, i, dm, in) + put(sample3(F("float3(dp%d, dp%d, dp%d)", i - 2, i - 1, i)));
        case 0xF: return put(sample2(F("t%u.ar", in)));
        case 0x10: return put(sample2(F("t%u.gb", in)));
        default: return put("0");
    }
}

std::string NativeDotInput(PixelDotMapping map, uint32_t src) {
    switch(map){
        case PixelDotMapping::Offset128:return F("sbyte(t%u.rgb, 128, 128, 127)",src);
        case PixelDotMapping::ComplementNormalized:return F("sbyte(t%u.rgb, -0.5, 255.5, 127.5)",src);
        case PixelDotMapping::Complement:return F("sbyte(t%u.rgb, 0, 256, 127)",src);
        default:return F("t%u.rgb",src);
    }
}

// Native semantic texture stages; no source definitions or mode words.
std::string NativeTexFetch(const PixelKey& k, const PixelTextureRouting& routes, int i) {
    const auto mode=k.native_textures.operations[i];
    const TexInfo& t = k.tex[i];
    const auto& route=routes.stages[i];
    uint32_t in=route.input_stage;auto dm=route.mapping;
    const std::string tc = F("tc%d", i);
    const char* q = tc.c_str();
    std::string norm = TextureCoordinateSuffix(t, i);
    auto put = [&](const std::string& v) { return F("float4 t%d = %s;\n", i, v.c_str()); };
    // dpN, or dpNn for stage N + 1's product taken early
    auto dp = [&](int n, int coord, PixelDotMapping map, uint32_t src) {
        return F("float dp%d%s = dot(tc%d.xyz, %s);\n", n, coord == n ? "" : "n", coord,
                 NativeDotInput(ReadsSigned(k, src, kSignedRgb) ? PixelDotMapping::Unsigned : map, src).c_str());
    };
    auto tex2d = [&](const std::string& uv) {
        if (t.flags & kTexWide) return F("spreadtap(tex%d, smp%d, %s, spread[%d], %s)", i, i, uv.c_str(), i, Hooks().ReadScale(t).c_str());
        return SampleTexture2D(t, i, uv);
    };
    auto cube = [&](const std::string& dir) {
        std::string c = Hooks().Cube(t, i, dir);
        return c.empty() ? F("tex%d.Sample(smp%d, %s)", i, i, dir.c_str()) : c;
    };
    auto sample2_stored = [&](const std::string& uv) {
        if (t.kind == kTex2D) return tex2d(F("(%s)%s", uv.c_str(), norm.c_str()));
        if (t.kind == kTexCube) return cube("float3(" + uv + ", 1)");
        if (t.kind == kTex3D) return F("tex%d.Sample(smp%d, float3(%s, 0))", i, i, uv.c_str());
        return std::string("float4(0,0,0,1)");
    };
    auto sample2 = [&](const std::string& uv) { return SignedSample(t, sample2_stored(uv)); };
    auto sample3_stored = [&](const std::string& uvw) {
        if (t.kind == kTex2D) return tex2d(F("(%s).xy%s", uvw.c_str(), norm.c_str()));
        if (t.kind == kTexCube) return cube(uvw);
        if (t.kind == kTex3D) return F("tex%d.Sample(smp%d, %s)", i, i, uvw.c_str());
        return std::string("float4(0,0,0,1)");
    };
    auto sample3 = [&](const std::string& uvw) { return SignedSample(t, sample3_stored(uvw)); };
    auto depth = [&](const std::string& ref) {
        return put(F("%s(tex%d, smp%d, (%s.xy / %s.w)%s, %s, %d, i.pos.xy, texsize[%d].xy)",
                     t.shadow == kF24ShadowDepth ? "shadow_f24" : "shadow", i, i, q, q, norm.c_str(), ref.c_str(),
                     t.shadow, i));
    };
    std::string s;
    switch (mode) {
        case PixelTextureOp::Zero: return put("float4(0,0,0,1)");
        case PixelTextureOp::Project2D: return t.shadow ? depth("0") : put(sample2(F("%s.xy / %s.w", q, q)));
        case PixelTextureOp::Project3D: return t.shadow ? depth(F("%s.z / %s.w", q, q)) : put(sample3(F("%s.xyz / %s.w", q, q)));
        case PixelTextureOp::Cube: return put(sample3(tc + ".xyz"));
        case PixelTextureOp::PassThrough: return put(tc);
        case PixelTextureOp::ClipPlane:  // clip plane: explicit per-coordinate signs determine clipping
            s = put("0");
            for (int j = 0; j < 4; j++) s += F("if (%s.%c %s 0) discard;\n", q, "xyzw"[j], (route.clip[j]==PixelClipSign::AtLeastZero) ? ">=" : "<");
            return s;
        case PixelTextureOp::Bump:
        case PixelTextureOp::BumpLuminance:  // bump env map: signed du dv through the 2x2 matrix, 7 scales by luminance
            s = ReadsSigned(k, in, ImageSignedBlue | ImageSignedGreen) ? F("float2 duv%d = t%u.bg;\n", i, in)
                                                                             : F("float2 duv%d = sbyte(t%u.bgr, 0, 256, 127).xy;\n", i, in);
            s += put(sample2(F("%s.xy + float2(dot(bumpmat[%d].xz, duv%d), dot(bumpmat[%d].yw, duv%d))", q, i, i, i, i)));
            if (mode == PixelTextureOp::BumpLuminance) s += F("t%d *= bumplum[%d].x * t%u.r + bumplum[%d].y;\n", i, i, in, i);
            return s;
        case PixelTextureOp::Dot2D: return dp(i, i, dm, in) + put(sample2(F("float2(dp%d, dp%d)", i - 1, i)));
        case PixelTextureOp::DotDepth:
        case PixelTextureOp::DotProduct: return dp(i, i, dm, in) + put("0");
        case PixelTextureOp::ReflectDiffuse:  // reflect diffuse at stage 2: stage 3's product early for the normal
            s = dp(i, i, dm, in) + dp(i, i + 1, routes.stages[3].mapping, routes.stages[3].input_stage);
            return s + put(sample3(F("float3(dp%d, dp%d, dp%dn)", i - 1, i, i)));
        case PixelTextureOp::ReflectSpecular:  // reflect specular at stage 3: eye from the three w
            s = dp(i, i, dm, in);
            s += F("float3 nrm%d = float3(dp%d, dp%d, dp%d), eye%d = float3(tc%d.w, tc%d.w, tc%d.w);\n", i, i - 2, i - 1, i, i, i - 2,
                   i - 1, i);
            s += F("float3 refl%d = 2 * nrm%d * dot(nrm%d, eye%d) / dot(nrm%d, nrm%d) - eye%d;\n", i, i, i, i, i, i, i);
            return s + put(sample3(F("refl%d", i)));
        case PixelTextureOp::ReflectConstantEye: {
            if(i!=3)throw std::invalid_argument("Native constant-eye reflection requires stage three");
            auto normal_component=[&](unsigned stage){const auto&r=routes.stages[stage];return F("dot(tc%u.xyz, %s)",stage,NativeDotInput(ReadsSigned(k,r.input_stage,kSignedRgb)?PixelDotMapping::Unsigned:r.mapping,r.input_stage).c_str());};
            const auto x=normal_component(1),y=normal_component(2),z=normal_component(3);
            s=F("float3 nrm3 = float3(%s, %s, %s);\n",x.c_str(),y.c_str(),z.c_str());
            s+="float3 refl3 = 2 * nrm3 * dot(nrm3, native_eye.xyz) / dot(nrm3, nrm3) - native_eye.xyz;\n";
            return s+put(sample3("refl3"));
        }
        case PixelTextureOp::Dot3D:
        case PixelTextureOp::DotCube: return dp(i, i, dm, in) + put(sample3(F("float3(dp%d, dp%d, dp%d)", i - 2, i - 1, i)));
        case PixelTextureOp::DependentAR: return put(sample2(F("t%u.ar", in)));
        case PixelTextureOp::DependentGB: return put(sample2(F("t%u.gb", in)));
        default: return put("0");
    }
}

const char* kPsSbyte = R"(
// unorm to byte b, less lo under 128 or hi from 128, over d
float3 sbyte(float3 u, float lo, float hi, float d) { float3 b = u * 255; return (b - (b >= 128 ? hi : lo)) / d; }
)";
// a filtered texel with the channels of m back as signed bytes
const char* kPsSignedTexture = R"(
float4 signedtex(float4 v, bool4 m, float lo, float hi) {
    float4 b = v * 255;
    return m ? max((b - (b >= 128 ? hi : lo)) / 127, -1) : v;
}
)";
const char* kPsTail = R"(float4 spreadtap(Texture2D t, SamplerState s, float2 uv, float4 w, float m) {
    float4 c = 0;
    int n = (int)w.z;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            float4 v = t.SampleLevel(s, uv + w.xy * (float2(x, y) - (n - 1) * 0.5), 0);
            c += float4(saturate(v.rgb * m), v.a);
        }
    return c / (n * n);
}
void alphatest(float a) {
    int f = (int)misc.y;
    int v = (int)round(a * 255), r = (int)misc.x;
    bool ok = f == 0 ? false : f == 1 ? v < r : f == 2 ? v == r : f == 3 ? v <= r : f == 4 ? v > r : f == 5 ? v != r : f == 6 ? v >= r : true;
    if (!ok) discard;
}
)";

std::string PsHelpers(temp_recomp::XboxPixelArithmetic arithmetic) {
    if (arithmetic == temp_recomp::XboxPixelArithmetic::ExplicitMultiplyAdd)
        return std::string(temp_recomp::XboxPixelExplicitSignedByte) + Hooks().Shadow() + kPsTail;
    return kPsSbyte + Hooks().Shadow() + kPsTail;
}

// fixed function texture stage arguments, D3DTA
std::string FfArg(uint32_t a, int stage, bool alpha) {
    std::string v;
    switch (a & 0xF) {
        case 0: v = "v0"; break;
        case 1: v = "cur"; break;
        case 2: v = F("t%d", stage); break;
        case 3: v = "tfactor"; break;
        case 4: v = "v1"; break;
        case 5: v = "tmp"; break;
        default: v = "cur"; break;
    }
    if (a & 0x20) v = "(" + v + ").aaaa";
    if (a & 0x10) v = "(1 - " + v + ")";
    return "(" + v + ")" + (alpha ? ".a" : ".rgb");
}

// D3DTOP
std::string FfOp(uint32_t op, const std::string& a1, const std::string& a2, const std::string& a0, int stage, bool alpha) {
    switch (op) {
        case 2: return a1;
        case 3: return a2;
        case 4: return a1 + " * " + a2;
        case 5: return a1 + " * " + a2 + " * 2";
        case 6: return a1 + " * " + a2 + " * 4";
        case 7: return a1 + " + " + a2;
        case 8: return a1 + " + " + a2 + " - 0.5";
        case 9: return "(" + a1 + " + " + a2 + " - 0.5) * 2";
        case 10: return a1 + " - " + a2;
        case 11: return a1 + " + " + a2 + " * (1 - " + a1 + ")";
        case 12: return "lerp(" + a2 + ", " + a1 + ", v0.a)";
        case 13: return "lerp(" + a2 + ", " + a1 + ", cur.a)";
        case 14: return F("lerp(%s, %s, t%d.a)", a2.c_str(), a1.c_str(), stage);
        case 15: return "lerp(" + a2 + ", " + a1 + ", tfactor.a)";
        case 16: return F("%s + %s * (1 - t%d.a)", a1.c_str(), a2.c_str(), stage);
        case 18: return alpha ? a1 : a1 + " + " + a2 + " * " + a1.substr(0, a1.size() - 4) + ".a";
        case 19: return alpha ? a1 : a1 + " * " + a2 + " + " + a1.substr(0, a1.size() - 4) + ".a";
        case 20: return alpha ? a1 : a1 + " + " + a2 + " * (1 - " + a1.substr(0, a1.size() - 4) + ".a)";
        case 21: return alpha ? a1 : "(1 - " + a1 + ") * " + a2 + " + " + a1.substr(0, a1.size() - 4) + ".a";
        case 22: return F("saturate(dot((%s - 0.5) * 2, (%s - 0.5) * 2))", alpha ? ("float3(" + a1 + ",0,0)").c_str() : a1.c_str(),
                          alpha ? ("float3(" + a2 + ",0,0)").c_str() : a2.c_str());
        case 23: return a0 + " + " + a1 + " * " + a2;
        case 24: return "lerp(" + a2 + ", " + a1 + ", " + a0 + ")";
        default: return alpha ? "cur.a" : "cur.rgb";
    }
}

// Native texture expressions; source arguments are decoded at the API boundary.
std::string NativeFfArg(FixedPixelArgument a, int stage, bool alpha) {
    std::string v;
    switch (a.source) {
        case FixedPixelSource::Diffuse: v = "v0"; break;
        case FixedPixelSource::Current: v = "cur"; break;
        case FixedPixelSource::Texture: v = F("t%d", stage); break;
        case FixedPixelSource::Factor: v = "tfactor"; break;
        case FixedPixelSource::Specular: v = "v1"; break;
        case FixedPixelSource::Temporary: v = "tmp"; break;
        default: v = "cur"; break;
    }
    if (a.alpha) v = "(" + v + ").aaaa";
    if (a.invert) v = "(1 - " + v + ")";
    return "(" + v + ")" + (alpha ? ".a" : ".rgb");
}

// Native operations preserve the original arithmetic/evaluation order.
std::string NativeFfOp(FixedPixelOp op, const std::string& a1, const std::string& a2, const std::string& a0, int stage, bool alpha) {
    switch (op) {
        case FixedPixelOp::First: return a1;
        case FixedPixelOp::Second: return a2;
        case FixedPixelOp::Multiply: return a1 + " * " + a2;
        case FixedPixelOp::Multiply2: return a1 + " * " + a2 + " * 2";
        case FixedPixelOp::Multiply4: return a1 + " * " + a2 + " * 4";
        case FixedPixelOp::Add: return a1 + " + " + a2;
        case FixedPixelOp::AddSigned: return a1 + " + " + a2 + " - 0.5";
        case FixedPixelOp::AddSigned2: return "(" + a1 + " + " + a2 + " - 0.5) * 2";
        case FixedPixelOp::Subtract: return a1 + " - " + a2;
        case FixedPixelOp::AddSmooth: return a1 + " + " + a2 + " * (1 - " + a1 + ")";
        case FixedPixelOp::BlendDiffuseAlpha: return "lerp(" + a2 + ", " + a1 + ", v0.a)";
        case FixedPixelOp::BlendCurrentAlpha: return "lerp(" + a2 + ", " + a1 + ", cur.a)";
        case FixedPixelOp::BlendTextureAlpha: return F("lerp(%s, %s, t%d.a)", a2.c_str(), a1.c_str(), stage);
        case FixedPixelOp::BlendFactorAlpha: return "lerp(" + a2 + ", " + a1 + ", tfactor.a)";
        case FixedPixelOp::BlendTextureAlphaPremultiplied: return F("%s + %s * (1 - t%d.a)", a1.c_str(), a2.c_str(), stage);
        case FixedPixelOp::MultiplyAlphaAddColor: return alpha ? a1 : a1 + " + " + a2 + " * " + a1.substr(0, a1.size() - 4) + ".a";
        case FixedPixelOp::MultiplyColorAddAlpha: return alpha ? a1 : a1 + " * " + a2 + " + " + a1.substr(0, a1.size() - 4) + ".a";
        case FixedPixelOp::MultiplyInverseAlphaAddColor: return alpha ? a1 : a1 + " + " + a2 + " * (1 - " + a1.substr(0, a1.size() - 4) + ".a)";
        case FixedPixelOp::MultiplyInverseColorAddAlpha: return alpha ? a1 : "(1 - " + a1 + ") * " + a2 + " + " + a1.substr(0, a1.size() - 4) + ".a";
        case FixedPixelOp::Dot3: return F("saturate(dot((%s - 0.5) * 2, (%s - 0.5) * 2))", alpha ? ("float3(" + a1 + ",0,0)").c_str() : a1.c_str(),
                          alpha ? ("float3(" + a2 + ",0,0)").c_str() : a2.c_str());
        case FixedPixelOp::MultiplyAdd: return a0 + " + " + a1 + " * " + a2;
        case FixedPixelOp::Lerp: return "lerp(" + a2 + ", " + a1 + ", " + a0 + ")";
        default: return alpha ? "cur.a" : "cur.rgb";
    }
}

}  // namespace

bool PixelKey::operator==(const PixelKey& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }

uint64_t PixelShaderKey(const PixelKey&k){
    static const bool compact=[] {const char*v=std::getenv("TEMP_RECOMP_COMPACT_PIXEL_KEY");
        if(!v||!std::strcmp(v,"1"))return true;
        if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_COMPACT_PIXEL_KEY must be 0 or 1");}();
    // Native immutable programs replace the raw combiner/stage words. Preserve
    // every field their HLSL consumes; source adapters and unknown modes retain
    // the complete legacy key. No shader arithmetic or cache content changes.
    const bool native=(k.programmable==1&&k.native_combiner_key&&!k.native_fixed_key)||
        (!k.programmable&&k.native_fixed_key&&!k.native_combiner_key);
    if(!compact||!native)return Hash(&k,sizeof(k));
    struct NativeKey {
        uint64_t fixed,combiner;
        PixelTextureModes textures;
        uint32_t programmable;
        TexInfo tex[4];
        uint32_t alphakill,flat,two_sided,proj,quad;
        uint32_t signed_source;
    } key{};
    static_assert(sizeof(NativeKey)==64);
    key.fixed=k.native_fixed_key;key.combiner=k.native_combiner_key;
    key.textures=k.native_textures;key.programmable=k.programmable;
    std::memcpy(key.tex,k.tex,sizeof(key.tex));
    key.alphakill=k.alphakill;key.flat=k.flat;key.two_sided=k.two_sided;
    key.proj=k.proj;key.quad=k.quad;key.signed_source=k.signed_source;
    return Hash(&key,sizeof(key),0x6e61746976657073ull);
}

std::string PixelHlsl(const PixelKey& k, const PixelCombinerProgram* native, const FixedPixelProgram* fixed) {
    return PixelHlsl(k, native, fixed, temp_recomp::XboxPixelArithmetic::Legacy);
}

std::string PixelHlsl(const PixelKey& k, const PixelCombinerProgram* native, const FixedPixelProgram* fixed,
                      temp_recomp::XboxPixelArithmetic arithmetic) {
    if((k.native_fixed_key!=0)!=(fixed!=nullptr)||(fixed&&(fixed->Key()!=k.native_fixed_key||k.programmable)))throw std::invalid_argument("Native fixed pixel key/program mismatch");
    if ((k.native_combiner_key != 0) != (native != nullptr) || (native && native->Key() != k.native_combiner_key))
        throw std::invalid_argument("Native pixel key/program mismatch");
    const bool constant_eye=native&&std::find(k.native_textures.operations.begin(),k.native_textures.operations.end(),PixelTextureOp::ReflectConstantEye)!=k.native_textures.operations.end();
    std::string s = Common(constant_eye);
    if(k.flat)for(unsigned i=0;i<4;++i){
        const char* names[]={"d0","d1","b0","b1"};
        const std::string declaration=F("    float4 %s : COLOR%u;",names[i],i);
        const auto at=s.find(declaration);
        if(at==std::string::npos)throw std::logic_error("Missing pixel color declaration");
        s.insert(at+4,"nointerpolation ");
    }
    s += PsHelpers(arithmetic);
    for (const auto& texture : k.tex)
        if (texture.rect >> kTexSignedShift) {
            s += kPsSignedTexture;
            break;
        }
    for (const auto& t : k.tex) {
        if (t.shadow != kF24ShadowDepth) continue;
        s += R"(
float4 shadow_f24(Texture2D<float> t, SamplerComparisonState s, float2 uv, float z, int fmt, float2 px, float2 size) {
    uint code = asuint(clamp(z, 0.0f, 1.0e30f)) >> 7;
    return t.SampleCmpLevelZero(s, uv, float(code) * 5.9604644775390625e-8f).xxxx;
}
)";
        break;
    }
    for (int i = 0; i < 4; i++) {
        const TexInfo& t = k.tex[i];
        const bool array_slice = (t.flags & kTexArraySlice) != 0;
        if (array_slice && (t.kind != kTex2D || t.shadow || (t.flags & kTexWide)))
            throw std::invalid_argument("Array slice requires an ordinary 2D sampler");
        const char* type = t.shadow ? "Texture2D<float>" : t.kind == kTex3D ? "Texture3D"
            : t.kind == kTexCube ? "TextureCube" : array_slice ? "Texture2DArray" : "Texture2D";
        s += F("%s tex%d : register(t%d);\n%s smp%d : register(s%d);\n", type, i, i, t.shadow ? "SamplerComparisonState" : "SamplerState", i, i);
        if (t.flags & (kTexClampWithBorderU | kTexClampWithBorderV)) {
            const auto u = t.flags & kTexClampWithBorderU ? "saturate(uv.x)" : "uv.x";
            const auto v = t.flags & kTexClampWithBorderV ? "saturate(uv.y)" : "uv.y";
            const auto coordinate = array_slice ? F("float3(%s, %s, 0)", u, v) : F("float2(%s, %s)", u, v);
            // Clamp the sample location while keeping the original gradients for mip selection.
            s += F("float4 sample_clamped%d(float2 uv) { return tex%d.SampleGrad(smp%d, %s, ddx(uv), ddy(uv)); }\n",
                   i, i, i, coordinate.c_str());
        }
        if (t.flags & (kTexQuincunx | kTexGaussian)) {
            // Centre and the eight texels around it: quincunx weighs the corners 1/8 and the centre 1/2, the 3x3
            // gaussian 1 2 1 / 2 4 2 / 1 2 1 over 16. A linear texture's coordinates were divided by its size already.
            const bool quincunx = (t.flags & kTexQuincunx) != 0;
            const char* at = array_slice ? "float3(uv + d, 0)" : "uv + d";
            s += F("float4 sample_blurred%d(float2 uv) {\n    float4 c = 0;\n    for (int y = -1; y <= 1; y++)\n"
                   "        for (int x = -1; x <= 1; x++) {\n            float w = %s;\n"
                   "            float2 d = float2(x, y) / texsize[%d].xy;\n"
                   "            c += w * tex%d.SampleLevel(smp%d, %s, 0);\n        }\n    return c;\n}\n",
                   i, quincunx ? "x == 0 && y == 0 ? 0.5 : x != 0 && y != 0 ? 0.125 : 0"
                               : "(2 - abs(x)) * (2 - abs(y)) / 16.0",
                   i, i, i, at);
        }
    }
    s += F("float4 main(VOut i, bool front : SV_IsFrontFace) : SV_Target {\n");
    s += "    float4 tc0 = i.tc0, tc1 = i.tc1, tc2 = i.tc2, tc3 = i.tc3;\n";
    s += k.two_sided ? "    float4 v0 = front ? i.d0 : i.b0, v1 = front ? i.d1 : i.b1;\n" : "    float4 v0 = i.d0, v1 = i.d1;\n";
    s += "    if (misc.w == 0 || misc.w == -1 || misc.w == -3) v1 = float4(0, 0, 0, 1);\n";
    s += "    float4 fogin = float4(fogcolor.rgb, saturate(i.fogamt));\n";
    std::string body;
    if (k.programmable) {
        for (int i = 0; i < 4; i++) {
            body += native?NativeTexFetch(k,native->Description().textures,i):TexFetch(k, i);
            body += Hooks().Fetched(k.tex[i], i);
        }
        for (int i = 0; i < 4; i++) {
            uint32_t m = (k.tex_modes >> (i * 5)) & 0x1F;
            bool fetch = native?PixelTextureSamples(k.native_textures.operations[i]):m && m != 4 && m != 5 && m != 0xA && m != 0x11;
            if (fetch && ((k.alphakill >> i) & 1)) body += F("if (t%d.a == 0) discard;\n", i);
        }
        bool mode0 = native?k.native_textures.operations[0]!=PixelTextureOp::Zero:bool(k.tex_modes & 0x1F);
        body += F("float4 r0 = float4(0, 0, 0, %s), r1 = 0;\n", mode0 ? "t0.a" : "1");
        if (native) {
            body += NativePixelCombinerHlsl(*native, arithmetic);
        } else {
            Ps ps{k};
            uint32_t n = std::min<uint32_t>(k.count & 0xFF, 8);
            for (uint32_t st = 0; st < n; st++) {
                ps.stage = int(st);
                ps.code += "{\n";
                std::string wc = ps.Stage(k.rgb_in[st], k.rgb_out[st], false, arithmetic);
                std::string wa = ps.Stage(k.a_in[st], k.a_out[st], true, arithmetic);
                ps.code += wc + wa + "}\n";
            }
            body += ps.code;
            if (k.final_abcd || k.final_efg) {
                ps.stage = 8;
                uint32_t fl = k.final_efg & 0xFF;
                ps.clamp_sum = fl & 0x80;
                ps.inv_v1 = fl & 0x40;
                ps.inv_r0 = fl & 0x20;
                ps.e = ps.Input(ParseIn(k.final_efg >> 24), false);
                ps.f = ps.Input(ParseIn((k.final_efg >> 16) & 0xFF), false);
                std::string A = ps.Input(ParseIn(k.final_abcd >> 24), false), B = ps.Input(ParseIn((k.final_abcd >> 16) & 0xFF), false),
                            C = ps.Input(ParseIn((k.final_abcd >> 8) & 0xFF), false), D = ps.Input(ParseIn(k.final_abcd & 0xFF), false),
                            G = ps.Input(ParseIn((k.final_efg >> 8) & 0xFF), true);
                body += "float4 outc;\n";
                body += "outc.rgb = " + D + " + " + temp_recomp::XboxPixelFinalBlend(C, B, A, arithmetic) + ";\n";
                body += "outc.a = " + G + ";\n";
            } else {
                body += "float4 outc = float4(lerp(fogin.rgb, r0.rgb + ((misc.w == -2 || misc.w == -4) ? v1.rgb : 0), (misc.w == -1 || misc.w == -2) ? 1 : fogin.a), r0.a);\n";
            }
        }
    } else if(fixed) {
        body += "float4 cur = v0, tmp = 0;\n";
        for (int i = 0; i < 4; i++) {
            const auto& stage=fixed->Description().stages[i];
            if(stage.color.operation==FixedPixelOp::Disable)break;
            const TexInfo& t = k.tex[i];
            std::string norm = TextureCoordinateSuffix(t, i);
            std::string uv = (k.proj >> i) & 1 ? F("(tc%d.xy / tc%d.w)%s", i, i, norm.c_str()) : F("tc%d.xy%s", i, norm.c_str());
            std::string cube;
            if (t.shadow)
                body += F("float4 t%d = %s(tex%d, smp%d, (tc%d.xy / tc%d.w)%s, tc%d.z / tc%d.w, %d, i.pos.xy, texsize[%d].xy);\n",
                          i, t.shadow == kF24ShadowDepth ? "shadow_f24" : "shadow", i,
                          i, i, i, norm.c_str(), i, i, t.shadow, i);
            else if (t.kind == kTex2D && (t.flags & kTexWide))
                body += F("float4 t%d = spreadtap(tex%d, smp%d, %s, spread[%d], %s);\n", i, i, i, uv.c_str(), i, Hooks().ReadScale(t).c_str());
            else if (t.kind == kTex2D)
                body += F("float4 t%d = %s;\n", i, SampleTexture2D(t,i,uv).c_str());
            else if (t.kind == kTexCube && !(cube = Hooks().Cube(t, i, F("tc%d.xyz", i))).empty()) body += F("float4 t%d = %s;\n", i, cube.c_str());
            else if (t.kind) body += F("float4 t%d = tex%d.Sample(smp%d, tc%d.xyz);\n", i, i, i, i);
            else body += F("float4 t%d = float4(1,1,1,1);\n", i);
            if (t.rect >> kTexSignedShift) body += F("t%d = %s;\n", i, SignedSample(t, F("t%d", i)).c_str());
            body += Hooks().Fetched(t, i);
            if ((k.alphakill >> i) & 1) body += F("if (t%d.a == 0) discard;\n", i);
            const char* dst = stage.output==FixedPixelOutput::Temporary ? "tmp" : "cur";
            std::string rgb = NativeFfOp(stage.color.operation, NativeFfArg(stage.color.inputs[0], i, false), NativeFfArg(stage.color.inputs[1], i, false), NativeFfArg(stage.color.inputs[2], i, false), i, false);
            std::string a = stage.alpha.operation==FixedPixelOp::Disable ? std::string("cur.a") : NativeFfOp(stage.alpha.operation, NativeFfArg(stage.alpha.inputs[0], i, true), NativeFfArg(stage.alpha.inputs[1], i, true), NativeFfArg(stage.alpha.inputs[2], i, true), i, true);
            body += F("{ float3 c3 = saturate(%s); float c1 = saturate(%s); %s = float4(c3, c1); }\n", rgb.c_str(), a.c_str(), dst);
        }
        body += "cur.rgb = saturate(cur.rgb + v1.rgb);\n";
        body += "float4 outc = float4(lerp(fogin.rgb, cur.rgb, (misc.w == -1 || misc.w == -2) ? 1 : fogin.a), cur.a);\n";
    } else {
        body += "float4 cur = v0, tmp = 0;\n";
        for (int i = 0; i < 4; i++) {
            const uint32_t* f = k.ff[i];
            if (f[0] <= 1) break;
            const TexInfo& t = k.tex[i];
            std::string norm = TextureCoordinateSuffix(t, i);
            std::string uv = (k.proj >> i) & 1 ? F("(tc%d.xy / tc%d.w)%s", i, i, norm.c_str()) : F("tc%d.xy%s", i, norm.c_str());
            std::string cube;
            if (t.shadow)
                body += F("float4 t%d = %s(tex%d, smp%d, (tc%d.xy / tc%d.w)%s, tc%d.z / tc%d.w, %d, i.pos.xy, texsize[%d].xy);\n",
                          i, t.shadow == kF24ShadowDepth ? "shadow_f24" : "shadow", i,
                          i, i, i, norm.c_str(), i, i, t.shadow, i);
            else if (t.kind == kTex2D && (t.flags & kTexWide))
                body += F("float4 t%d = spreadtap(tex%d, smp%d, %s, spread[%d], %s);\n", i, i, i, uv.c_str(), i, Hooks().ReadScale(t).c_str());
            else if (t.kind == kTex2D)
                body += F("float4 t%d = %s;\n", i, SampleTexture2D(t,i,uv).c_str());
            else if (t.kind == kTexCube && !(cube = Hooks().Cube(t, i, F("tc%d.xyz", i))).empty()) body += F("float4 t%d = %s;\n", i, cube.c_str());
            else if (t.kind) body += F("float4 t%d = tex%d.Sample(smp%d, tc%d.xyz);\n", i, i, i, i);
            else body += F("float4 t%d = float4(1,1,1,1);\n", i);
            if (t.rect >> kTexSignedShift) body += F("t%d = %s;\n", i, SignedSample(t, F("t%d", i)).c_str());
            body += Hooks().Fetched(t, i);
            if ((k.alphakill >> i) & 1) body += F("if (t%d.a == 0) discard;\n", i);
            const char* dst = f[8] == 5 ? "tmp" : "cur";
            std::string rgb = FfOp(f[0], FfArg(f[1], i, false), FfArg(f[2], i, false), FfArg(f[3], i, false), i, false);
            std::string a = f[4] <= 1 ? std::string("cur.a") : FfOp(f[4], FfArg(f[5], i, true), FfArg(f[6], i, true), FfArg(f[7], i, true), i, true);
            body += F("{ float3 c3 = saturate(%s); float c1 = saturate(%s); %s = float4(c3, c1); }\n", rgb.c_str(), a.c_str(), dst);
        }
        body += "cur.rgb = saturate(cur.rgb + v1.rgb);\n";
        body += "float4 outc = float4(lerp(fogin.rgb, cur.rgb, (misc.w == -1 || misc.w == -2) ? 1 : fogin.a), cur.a);\n";
    }
    body += "alphatest(outc.a);\n" + Hooks().Output();
    // The console's signed blend equations read the fragment's bytes as two's complement: 0xFF is -1/255.
    if (k.signed_source) body += "{ const float4 b = round(saturate(outc) * 255); outc = (b >= 128 ? b - 256 : b) / 255; }\n";
    body += "return outc;\n}\n";
    s += body;
    return k.quad ? QuadHlsl(std::move(s)) : s;
}

// the vertex shader hands on the pixel position as drawn and as pulled (e), the pixel shader takes the stretch back out
std::string QuadHlsl(std::string s) {
    auto sub = [&](const char* at, const char* before, const char* after) {
        size_t p = s.find(at);
        if (p != std::string::npos) s.replace(p, std::strlen(at), std::string(before) + at + after);
    };
    sub("    float fogamt : TEXCOORD4;\n", "", "    noperspective float4 e : TEXCOORD5;\n");
    sub("    if (abs(p.x - (surf.x - 0.5)) < 1e-3) p.x = surf.x;\n", "    o.e.xy = p.xy;\n", "");
    sub("    if (abs(p.y - 0.5) < 1e-3) p.y = first;\n", "", "    o.e.zw = p.xy;\n");
    sub("    o.pos = cp;\n", "    o.e = float4(sp, (float2(cp.x, -cp.y) / cp.w + 1) * 0.5 * surf.xy);\n", "");
    sub("float4 main(VOut i, bool front", R"(float4 unstretch(float4 t, float4 e) {
    float2 d = e.zw - e.xy, g = float2(ddx(e.x), ddy(e.y));
    return t + (d.x ? d.x / g.x * ddx(t) : 0) + (d.y ? d.y / g.y * ddy(t) : 0);
}
)", "");
    for (int i = 0; i < 4; i++) sub(F("i.tc%d", i).c_str(), "unstretch(", ", i.e)");
    return s;
}

} // namespace gpu
