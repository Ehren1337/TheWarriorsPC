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
// Preserved native pipeline state from the project's bundled renderer.
#pragma once
#include <array>
#include <cstdint>
#include <type_traits>

namespace gpu {
enum class BlendFactor : uint32_t { Zero, One, SourceColor, InvSourceColor, SourceAlpha, InvSourceAlpha,
    DestAlpha, InvDestAlpha, DestColor, InvDestColor, SourceAlphaSaturate, Constant, InvConstant };
// AddSigned and ReverseSubtractSigned are the console's own: the source's bytes are two's complement (0xFF is
// -1/255), both factors are ignored, and the unsigned target's result is clamped to 0 to 1.
enum class BlendOperation : uint32_t { Add, Subtract, ReverseSubtract, Min, Max, AddSigned, ReverseSubtractSigned };
enum class CompareFunction : uint32_t { Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always };
enum class StencilOperation : uint32_t { Keep, Zero, Replace, IncrementClamp, DecrementClamp, Invert, IncrementWrap, DecrementWrap };
enum class CullMode : uint32_t { None, Clockwise, CounterClockwise };
enum class FillMode : uint32_t { Solid, Wireframe };
enum class BlendConstantEncoding : uint32_t { Float, Unorm8 };

// Native graphics inputs. No console state indexes, method numbers, packed
// colors or source API enum values. Depth bias is expressed relative to the
// supplied depth range; target resolution scaling remains renderer-owned.
struct PipelineDynamicState {
    std::array<float,4> blend_constant{};
    std::array<uint8_t,4> blend_unorm8{};
    BlendConstantEncoding blend_encoding = BlendConstantEncoding::Float;
    uint32_t stencil_reference = 0;
};

struct PipelineState {
    uint32_t blend_enabled = 0;
    BlendFactor source_color = BlendFactor::One, source_alpha = BlendFactor::One;
    BlendFactor dest_color = BlendFactor::Zero, dest_alpha = BlendFactor::Zero;
    BlendOperation blend_operation = BlendOperation::Add;
    uint32_t color_write_mask = 15;
    uint32_t depth_enabled = 0, depth_write = 0;
    CompareFunction depth_compare = CompareFunction::Always;
    uint32_t stencil_enabled = 0;
    CompareFunction stencil_compare = CompareFunction::Always;
    uint32_t stencil_read_mask = 255, stencil_write_mask = 255;
    StencilOperation stencil_fail = StencilOperation::Keep, stencil_depth_fail = StencilOperation::Keep,
                     stencil_pass = StencilOperation::Keep;
    CullMode cull = CullMode::None;
    FillMode fill = FillMode::Solid;
    uint32_t depth_bias_enabled = 0;
    float depth_bias = 0, slope_bias = 0, depth_range = 1;
};
static_assert(std::is_trivially_copyable_v<PipelineState> && std::is_standard_layout_v<PipelineState>);
// Compact native PSO-cache representation; independent color/alpha factors.
inline uint32_t PackBlendFactors(BlendFactor color, BlendFactor alpha) {
    return uint32_t(color) | (uint32_t(alpha) << 8);
}
} // namespace gpu
