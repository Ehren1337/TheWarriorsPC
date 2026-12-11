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
#include "xbox_fixed_vertex_hlsl.h"
#include "xbox_vertex_shader_hlsl.h"

#include <algorithm>
#include <stdexcept>

namespace gpu {

using namespace shader_source;

// D3D's fixed function vertex pipeline: transform, lighting in view space, texture coordinate generation and transforms
std::string FixedVertexHlsl(uint16_t regs, bool pretransformed, uint64_t decode, const FixedKey& f) {
    const uint32_t blend = pretransformed ? 0 : FixedVertexBlend(f);
    if (blend > 6) throw std::invalid_argument("Unsupported fixed function vertex blend mode");
    std::string s = Common();
    // Only blending shaders declare the suffix, so every other shader's text, key and upload stay as they were.
    if (blend)
        s.insert(s.rfind("};"), "    float4 native_eye;\n    float4 native_f24;\n    float4x4 wvb[3];\n"
                                "    float4x4 wvnb[3];\n    float4x4 pv;\n");
    s += kVsHelpers;
    s += VsInputs(regs, decode);
    s += kVsPrologue;
    auto v = [&](int r, const char* def) { return (regs >> r) & 1 ? F("i.v%d", r) : std::string(def); };
    bool lit = !pretransformed && (f.light & 1);
    if (pretransformed) {
        s += "    float4 rhw = " + v(0, "float4(0,0,0,1)") + ";\n";
        s += "    float w = rhw.w == 0 ? 1 : 1 / rhw.w;\n";
        s += "    oPos = float4(rhw.xy, rhw.z / surf.z, w);\n";
    } else if (blend) {
        // Each matrix moves the vertex and its normal into view space, weighted by the blend weights (register 1)
        const uint32_t matrices = (blend + 3) / 2;
        const bool remainder = blend & 1;
        s += "    float4 ip = float4(" + v(0, "float4(0,0,0,1)") + ".xyz, 1);\n";
        s += "    float4 in4 = float4(" + v(2, "float4(0,0,0,0)") + ".xyz, 0);\n";
        s += "    float4 bw = " + v(1, "float4(0,0,0,0)") + ";\n";
        s += "    float4 ep = 0;\n    float3 vn = 0;\n";
        if (remainder) s += "    float rest = 1;\n";
        for (uint32_t m = 0; m < matrices; m++) {
            std::string weight = F("bw.%c", "xyzw"[m]);
            if (remainder && m + 1 == matrices) weight = "rest";
            else if (remainder) s += F("    rest -= bw.%c;\n", "xyzw"[m]);
            const std::string position = m ? F("wvb[%u]", m - 1) : std::string("wv");
            const std::string normal = m ? F("wvnb[%u]", m - 1) : std::string("wvn");
            s += "    ep += mul(ip, " + position + ") * " + weight + ";\n";
            s += "    vn += mul(in4, " + normal + ").xyz * " + weight + ";\n";
        }
        s += "    float4 cp = mul(ep, pv);\n";
        s += "    float3 vp = ep.xyz;\n";
        if (f.light & 8) s += "    vn = dot(vn, vn) > 0 ? normalize(vn) : vn;\n";
    } else {
        s += "    float4 ip = float4(" + v(0, "float4(0,0,0,1)") + ".xyz, 1);\n";
        s += "    float4 cp = mul(ip, wvp);\n";
        s += "    float3 vp = mul(ip, wv).xyz;\n";
        s += "    float3 vn = mul(float4(" + v(2, "float4(0,0,0,0)") + ".xyz, 0), wvn).xyz;\n";
        if (f.light & 8) s += "    vn = dot(vn, vn) > 0 ? normalize(vn) : vn;\n";
    }
    if (lit) {
        // D3DMCS: 1 the vertex diffuse, 2 its specular, else the material
        auto src = [&](int field, const char* mat) {
            uint32_t m = (f.light >> (8 + field * 2)) & 3;
            if (m == 1 && ((regs >> 3) & 1)) return std::string("i.v3");
            if (m == 2 && ((regs >> 4) & 1)) return std::string("i.v4");
            return std::string(mat);
        };
        s += "    float4 md = " + src(0, "mat[0]") + ", ms = " + src(1, "mat[2]") + ", ma = " + src(2, "mat[1]") +
             ", me = " + src(3, "mat[3]") + ";\n";
        s += "    float3 la = 0, ld = 0, ls = 0;\n";
        s += (f.light & 4) ? "    float3 eye = -normalize(vp);\n" : "    float3 eye = float3(0, 0, 1);\n";
        for (int n = 0; n < 8; n++) {
            uint32_t type = (f.types >> (n * 2)) & 3;  // D3DLIGHTTYPE: 1 point, 2 spot, 3 directional
            if (!type) continue;
            int b = n * 7;
            s += "    {\n        float3 l;\n        float att = 1;\n";
            if (type == 3) {
                s += F("        l = -normalize(lt[%d].xyz);\n", b + 4);
            } else {
                s += F("        float3 d = lt[%d].xyz - vp;\n        float dist = length(d);\n        l = d / max(dist, 1e-6);\n", b + 3);
                s += F("        att = dist > lt[%d].w ? 0 : 1 / max(lt[%d].x + lt[%d].y * dist + lt[%d].z * dist * dist, 1e-6);\n", b + 3, b + 5,
                       b + 5, b + 5);
                if (type == 2) {
                    s += F("        float rho = dot(-l, normalize(lt[%d].xyz));\n", b + 4);
                    s += F("        att *= rho > lt[%d].x ? 1 : rho <= lt[%d].y ? 0 : pow(saturate((rho - lt[%d].y) / (lt[%d].x - lt[%d].y)), lt[%d].w);\n",
                           b + 6, b + 6, b + 6, b + 6, b + 6, b + 4);
                }
            }
            s += F("        la += att * lt[%d].rgb;\n", b + 2);
            s += "        float nl = dot(vn, l);\n";
            s += F("        ld += att * lt[%d].rgb * max(nl, 0);\n", b);
            if (f.light & 2) s += F("        if (nl > 0) ls += att * lt[%d].rgb * pow(max(dot(vn, normalize(l + eye)), 0), mat[4].x);\n", b + 1);
            s += "    }\n";
        }
        s += "    oD0 = float4(me.rgb + ma.rgb * (amb.rgb + la) + md.rgb * ld, md.a);\n";
        s += (f.light & 2) ? "    oD1 = float4(ms.rgb * ls, ms.a);\n" : "    oD1 = float4(0,0,0,0);\n";
    } else {
        s += "    oD0 = " + v(3, "float4(1,1,1,1)") + ";\n";
        s += "    oD1 = " + v(4, "float4(0,0,0,0)") + ";\n";
    }
    s += "    oB0 = oD0;\n    oB1 = oD1;\n";
    for (int t = 0; t < 4; t++) {
        uint32_t u = f.tex[t], set = u & 3, gen = (u >> 4) & 7, count = (u >> 8) & 7, size = (u >> 12) & 7;
        std::string in = v(9 + int(set), "float4(0,0,0,1)");
        if (pretransformed || (!gen && !count)) {
            s += F("    oT%d = %s;\n", t, in.c_str());
            continue;
        }
        // generated coordinates are view space; a transform takes the set with 1 after its last element
        std::string c = gen == 1 ? "float4(vn, 1)" : gen == 2 ? "float4(vp, 1)" : gen == 3 ? "float4(reflect(normalize(vp), vn), 1)"
                        : size == 1 ? F("float4(%s.x, 1, 0, 0)", in.c_str()) : size == 2 ? F("float4(%s.xy, 1, 0)", in.c_str())
                        : size == 3 ? F("float4(%s.xyz, 1)", in.c_str()) : in;
        if (!count) {
            s += F("    oT%d = %s;\n", t, c.c_str());
            continue;
        }
        s += F("    {\n        float4 tc = mul(%s, tm[%d]);\n", c.c_str(), t);
        if (u & 0x800) {
            // The Xbox three-component projective matrix places its third
            // output in Q and clears R for 2D and 3D coordinate sources.
            const bool third_is_q = count == 3 &&
                (size == 2 || size == 3 || (gen >= 1 && gen <= 3));
            s += F("        oT%d = float4(tc.xy, %s, tc[%u]);\n",
                   t, third_is_q ? "0" : "tc.z", std::min<uint32_t>(count, 4) - 1);
        } else {
            s += F("        oT%d = float4(tc.xy, %s, 1);\n", t, count >= 3 ? "tc.z" : "0");
        }
        s += "    }\n";
    }
    s += "    oFog = " + v(5, "float4(0,0,0,0)") + ";\n";
    if (pretransformed) return s + kVsEpilogue;
    s += R"(
    VOut o;
    // like the pretransformed ones, target sized passes end half a console pixel short of the far edges
    float2 sp = (float2(cp.x, -cp.y) / cp.w + 1) * 0.5 * surf.xy;
    if (abs(sp.x - (surf.x - 0.5)) < 1e-3) cp.x = cp.w;
    if (abs(sp.y - (surf.y - 0.5)) < 1e-3) cp.y = -cp.w;
    o.pos = cp;
    o.d0 = saturate(oD0);
    o.d1 = saturate(oD1);
    o.b0 = o.d0;
    o.b1 = o.d1;
    o.tc0 = oT0;
    o.tc1 = oT1;
    o.tc2 = oT2;
    o.tc3 = oT3;
    float fogDistance = abs(cp.z);
    if (fogp.w < 0) {
        uint input = uint(-fogp.w) >> 3;
        fogDistance = input == 0 ? oD1.a : input == 1 ? length(vp.xyz) : input == 2 ? vp.z : input == 3 ? abs(vp.z) : oFog.x;
    }
    o.fogamt = fogfactor(fogDistance);
    return o;
}
)";
    return s;
}

std::string ScaledLineHlsl(){return Common()+R"(
[maxvertexcount(4)]
void main(line VOut input[2], inout TriangleStream<VOut> output) {
    float2 p0=input[0].pos.xy/input[0].pos.w;
    float2 p1=input[1].pos.xy/input[1].pos.w;
    float2 direction=(p1-p0)*float2(surf.x,-surf.y);
    float lengthSquared=dot(direction,direction);
    if (!(lengthSquared>0) || any(!isfinite(p0)) || any(!isfinite(p1))) return;
    float2 normal=float2(-direction.y,direction.x)*rsqrt(lengthSquared);
    float2 delta=normal*float2(1/surf.x,-1/surf.y);
    // Square end coverage is safe for the selected ZERO/ZERO clearing blend:
    // adjacent segments write the same zero at their shared source pixel.
    float2 cap=direction*rsqrt(lengthSquared)*float2(1/surf.x,-1/surf.y);
    VOut a=input[0], b=input[0], c=input[1], d=input[1];
    a.pos.xy+=(delta-cap)*a.pos.w;b.pos.xy+=(-delta-cap)*b.pos.w;
    c.pos.xy+=(delta+cap)*c.pos.w;d.pos.xy+=(-delta+cap)*d.pos.w;
    output.Append(a);output.Append(b);output.Append(c);output.Append(d);
    output.RestartStrip();
}
)";}

} // namespace gpu
