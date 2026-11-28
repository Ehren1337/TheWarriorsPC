#pragma once

#include <string>
#include <string_view>

namespace temp_recomp {

enum class XboxPixelArithmetic { Legacy, ExplicitMultiplyAdd };

inline std::string XboxPixelMultiplyAdd(std::string_view a, std::string_view b, std::string_view addend) {
    return std::string("mad(").append(a).append(", ").append(b).append(", ").append(addend).append(")");
}

inline std::string XboxPixelFinalBlend(std::string_view start, std::string_view end,
                                      std::string_view weight, XboxPixelArithmetic arithmetic) {
    if (arithmetic == XboxPixelArithmetic::ExplicitMultiplyAdd) {
        const auto delta = std::string("(").append(end).append(") - (").append(start).append(")");
        return XboxPixelMultiplyAdd(weight, delta, start);
    }
    return std::string("lerp(").append(start).append(", ").append(end).append(", ").append(weight).append(")");
}

inline constexpr std::string_view XboxPixelExplicitSignedByte = R"(
// unorm to byte b, less lo under 128 or hi from 128, over d
float3 sbyte(float3 u, float lo, float hi, float d) { float3 b = u * 255; return mad(u, 255, -(b >= 128 ? hi : lo)) / d; }
)";

} // namespace temp_recomp
