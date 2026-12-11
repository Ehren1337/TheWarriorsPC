#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace temp_recomp {

enum class F24VertexDepth { ProgramWindowZ, NormalizedRhw, ProjectedClipZ };

inline void ReplaceF24ShaderText(std::string& source, std::string_view from, std::string_view to) {
    const auto at = source.find(from);
    if (at == std::string::npos || source.find(from, at + from.size()) != std::string::npos)
        throw std::logic_error("Unexpected native F24 shader layout");
    source.replace(at, from.size(), to);
}

inline void AddF24DepthVarying(std::string& source) {
    ReplaceF24ShaderText(source, "    float fogamt : TEXCOORD4;\n",
        "    float fogamt : TEXCOORD4;\n"
        "    noperspective float xbox_window_z : TEXCOORD6;\n");
}

inline void WrapF24IntegerPosition(std::string& source, uint16_t registers) {
    const bool decoded = source.find("VOut main(VRaw ri)") != std::string::npos;
    const std::string base = decoded ? "VRaw" : "VIn";
    const auto start = source.find("struct " + base + " {");
    const auto finish = source.find("};", start);
    if (start == std::string::npos || finish == std::string::npos)
        throw std::logic_error("Missing native F24 vertex input");
    std::string raw = source.substr(start, finish + 2 - start);
    ReplaceF24ShaderText(raw, "struct " + base, "struct F24VertexInput");
    ReplaceF24ShaderText(raw, "    float4 v0 : ATTR0;\n", "    uint4 v0 : ATTR0;\n");
    ReplaceF24ShaderText(source, "VOut main(" + base + (decoded ? " ri)" : " i)"),
        "VOut UnwrapXboxVertex(" + base + (decoded ? " ri)" : " i)"));
    source += "\n" + raw + "\n";
    source += "VOut main(F24VertexInput raw) {\n    " + base + " input;\n    input.v0 = asfloat(raw.v0);\n";
    for (unsigned r = 1; r < 16; ++r) {
        if (!((registers >> r) & 1)) continue;
        const std::string name = ".v" + std::to_string(r);
        source += "    input" + name + " = raw" + name + ";\n";
    }
    source += "    VOut output = UnwrapXboxVertex(input);\n"
              "    output.xbox_window_z = XboxWindowDepth(raw.v0.z);\n"
              "    return output;\n}\n";
}

inline std::string F24VertexShader(std::string source, F24VertexDepth mode, bool integer_position,
                                   uint16_t registers) {
    AddF24DepthVarying(source);
    // Shader arithmetic can flush a guest normalized denormal to zero.
    // Expand its integer mantissa directly to Xbox window units first.
    constexpr const char* expand = R"(
float XboxWindowDepth(uint bits) {
    if ((bits & 0x7f800000u) != 0) return asfloat(bits) * 1.0e30f;
    float magnitude = float(bits & 0x7fffffu) * 1.401298464324817e-15f;
    return (bits & 0x80000000u) != 0 ? -magnitude : magnitude;
}
)";
    if (mode != F24VertexDepth::ProgramWindowZ)
        ReplaceF24ShaderText(source, "cbuffer VC :", std::string(expand) + "cbuffer VC :");
    switch (mode) {
    case F24VertexDepth::ProgramWindowZ:
        ReplaceF24ShaderText(source, "    o.pos = q;\n",
            "    o.pos = q;\n    o.xbox_window_z = p.z;\n");
        break;
    case F24VertexDepth::NormalizedRhw: {
        // surf.w is the widened frame's offset here, not the first host pixel center: near edges stay where they are
        ReplaceF24ShaderText(source, "    float first = surf.w;\n", "    float first = 0.5;\n");
        ReplaceF24ShaderText(source, "    precise float4 p = oPos;\n",
            "    precise float4 p = oPos;\n    p.x += surf.w;\n");
        if (integer_position) {
            // Only the integer input crosses the IA boundary. Preserve the
            // existing FVF/system shader and its typed float calculations.
            ReplaceF24ShaderText(source, "    o.pos = q;\n", "    o.pos = q;\n    o.xbox_window_z = 0;\n");
            WrapF24IntegerPosition(source, registers);
        } else {
            ReplaceF24ShaderText(source, "    o.pos = q;\n",
                "    o.pos = q;\n    o.xbox_window_z = XboxWindowDepth(asuint(i.v0.z));\n");
        }
        break;
    }
    case F24VertexDepth::ProjectedClipZ:
        ReplaceF24ShaderText(source, "    o.pos = cp;\n",
            "    o.pos = cp;\n    o.xbox_window_z = XboxWindowDepth(asuint(cp.z / cp.w));\n");
        break;
    }
    return source;
}

inline std::string F24PixelShader(std::string source, bool bias) {
    AddF24DepthVarying(source);
    if (bias) {
        const auto first = source.find("cbuffer DC :");
        const auto end = source.find("};", first);
        if (first == std::string::npos || end == std::string::npos)
            throw std::logic_error("Missing native F24 draw constants");
        const auto eye = source.find("float4 native_eye;", first);
        if (eye < end) source.insert(end, "    float4 native_f24;\n");
        else source.insert(end, "    float4 native_eye;\n    float4 native_f24;\n");
    }
    ReplaceF24ShaderText(source, "float4 main(VOut i, bool front : SV_IsFrontFace) : SV_Target {\n",
        "struct F24PixelOutput {float4 color : SV_Target; float depth : SV_Depth;};\n"
        "F24PixelOutput main(VOut i, bool front : SV_IsFrontFace) {\n");
    std::string output = "precise float z = i.xbox_window_z;\n";
    if (bias) output +=
        "float slope = max(abs(ddx(z)) * native_f24.y, abs(ddy(z)) * native_f24.z);\n"
        "z = z + native_f24.x + native_f24.w * slope;\n";
    output +=
        "F24PixelOutput pixel;\n"
        "pixel.color = outc;\n"
        "uint code = asuint(max(0.0f, min(z, 1.0e30f))) >> 7;\n"
        "pixel.depth = float(code) * 5.9604644775390625e-8f;\n"
        "return pixel;\n";
    ReplaceF24ShaderText(source, "return outc;\n", output);
    return source;
}

} // namespace temp_recomp
