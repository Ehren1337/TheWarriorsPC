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
// Carried forward from runtime/xdk/simple_state.h.
#pragma once
#include <cstddef>
#include <cstdint>
#include "../../render/draw_controls.h"
namespace xdk::simple {
// Simple render states reach the API as (method, value) pairs; the method is the key the XDK's own
// D3DSIMPLERENDERSTATEENCODE table assigns to each state.
enum : uint32_t {
    kMAlphaTestEnable = 0x300,
    kMBlendEnable = 0x304,
    kMDitherEnable = 0x310,
    kMAlphaFunc = 0x33C,
    kMAlphaRef = 0x340,
    kMSrcBlend = 0x344,
    kMDestBlend = 0x348,
    kMBlendColor = 0x34C,
    kMBlendOp = 0x350,
    kMZFunc = 0x354,
    kMColorWriteEnable = 0x358,
    kMZWriteEnable = 0x35C,
    kMStencilWriteMask = 0x360,
    kMStencilFunc = 0x364,
    kMStencilRef = 0x368,
    kMStencilMask = 0x36C,
    kMStencilZFail = 0x374,
    kMStencilPass = 0x378,
    kMShadeMode = 0x37C,
    kMSolidOffsetEnable = 0x338,
    kMSlopeScale = 0x384,
    kMDepthOffset = 0x388,
    kMPsAlphaInputs = 0x260,     // 8
    kMPsFinalAbcd = 0x288,
    kMPsFinalEfgh = 0x28C,
    kMPsConstant0 = 0xA60,       // 8
    kMPsConstant1 = 0xA80,       // 8
    kMPsAlphaOutputs = 0xAA0,    // 8
    kMPsRgbInputs = 0xAC0,       // 8
    kMPsCompareMode = 0x17F8,
    kMPsFinalConstant0 = 0x1E20,
    kMPsFinalConstant1 = 0x1E24,
    kMPsRgbOutputs = 0x1E40,     // 8
    kMPsCombinerCount = 0x1E60,
    kMPsDotMapping = 0x1E74,
    kMPsInputTexture = 0x1E78,
    kMDepthClipControl = 0x1D78,
};

inline constexpr size_t kWordCount = 0x800;
// A mapping only: the caller owns ordering, synchronization and dirty marking.
inline uint32_t* NativeField(gpu::DrawControls& out, uint32_t method) noexcept {
    switch (method) {
        case kMAlphaTestEnable: return &out.alpha_test_enable;
        case kMBlendEnable: return &out.blend_enable;
        case kMAlphaFunc: return &out.alpha_function;
        case kMAlphaRef: return &out.alpha_reference;
        case kMSrcBlend: return &out.blend_source;
        case kMDestBlend: return &out.blend_destination;
        case kMBlendColor: return &out.blend_color;
        case kMBlendOp: return &out.blend_operation;
        case kMZFunc: return &out.depth_function;
        case kMColorWriteEnable: return &out.color_write_mask;
        case kMZWriteEnable: return &out.depth_write;
        case kMStencilWriteMask: return &out.stencil_write_mask;
        case kMStencilFunc: return &out.stencil_function;
        case kMStencilRef: return &out.stencil_reference;
        case kMStencilMask: return &out.stencil_read_mask;
        case kMStencilZFail: return &out.stencil_depth_fail;
        case kMStencilPass: return &out.stencil_pass;
        case kMShadeMode: return &out.shade_mode;
        case kMSolidOffsetEnable: return &out.solid_offset_enable;
        case kMSlopeScale: return &out.slope_scale;
        case kMDepthOffset: return &out.depth_offset;
        case kMPsFinalConstant0: return &out.combiner.final0;
        case kMPsFinalConstant1: return &out.combiner.final1;
        default: break;
    }
    if (!(method & 3)) {
        if (method >= kMPsConstant0 && method < kMPsConstant0 + 32) return &out.combiner.c0[(method-kMPsConstant0)/4];
        if (method >= kMPsConstant1 && method < kMPsConstant1 + 32) return &out.combiner.c1[(method-kMPsConstant1)/4];
    }
    return nullptr;
}
} // namespace xdk::simple
