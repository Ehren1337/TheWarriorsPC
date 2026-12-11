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
// Carried forward from runtime/xdk/fixed_pixel_source.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include <cstdlib>
#include <cstring>
#include <optional>
namespace xdk {
inline gpu::FixedPixelArgument DecodeFixedPixelArgument(uint32_t word){
    const auto source=word&15;
    return {source<=5?gpu::FixedPixelSource(source):gpu::FixedPixelSource::Current,bool(word&32),bool(word&16)};
}
inline gpu::FixedPixelOp DecodeFixedPixelOp(uint32_t word){
    using O=gpu::FixedPixelOp;
    constexpr O ops[]{O::Disable,O::Disable,O::First,O::Second,O::Multiply,O::Multiply2,O::Multiply4,O::Add,O::AddSigned,O::AddSigned2,O::Subtract,O::AddSmooth,O::BlendDiffuseAlpha,O::BlendCurrentAlpha,O::BlendTextureAlpha,O::BlendFactorAlpha,O::BlendTextureAlphaPremultiplied,O::RetainCurrent,O::MultiplyAlphaAddColor,O::MultiplyColorAddAlpha,O::MultiplyInverseAlphaAddColor,O::MultiplyInverseColorAddAlpha,O::Dot3,O::MultiplyAdd,O::Lerp};
    return word<std::size(ops)?ops[word]:O::RetainCurrent;
}
inline gpu::FixedPixelDescription DecodeFixedPixelDescription(const gpu::State& state,
                                                             std::optional<uint8_t> alpha_kill = {}){
    gpu::FixedPixelDescription out;out.vertex_projects=true;bool active=true;
    for(unsigned i=0;i<4;++i){const auto& t=state.tss[i];auto& stage=out.stages[i];stage.projected=bool(t[gpu::kTssTextureTransformFlags]&256);
        stage.alpha_kill=alpha_kill ? bool(*alpha_kill & (1u << i)) : t[gpu::kTssAlphaKill]==4;
        if(!active||t[gpu::kTssColorOp]<=1){active=false;continue;}
        stage.color.operation=DecodeFixedPixelOp(t[gpu::kTssColorOp]);stage.alpha.operation=DecodeFixedPixelOp(t[gpu::kTssAlphaOp]);
        stage.color.inputs={DecodeFixedPixelArgument(t[gpu::kTssColorArg1]),DecodeFixedPixelArgument(t[gpu::kTssColorArg2]),DecodeFixedPixelArgument(t[gpu::kTssColorArg0])};
        stage.alpha.inputs={DecodeFixedPixelArgument(t[gpu::kTssAlphaArg1]),DecodeFixedPixelArgument(t[gpu::kTssAlphaArg2]),DecodeFixedPixelArgument(t[gpu::kTssAlphaArg0])};stage.output=t[gpu::kTssResultArg]==5?gpu::FixedPixelOutput::Temporary:gpu::FixedPixelOutput::Current;
    }
    return out;
}
inline std::shared_ptr<const gpu::FixedPixelProgram> CaptureRequiredFixedPixels(
    const gpu::State& state, std::optional<uint8_t> alpha_kill = {}){
    auto description=DecodeFixedPixelDescription(state, alpha_kill);
    if(state.fixed_pixel&&state.fixed_pixel->Description()==description)return state.fixed_pixel;
    return gpu::CreateFixedPixelProgram(description);
}
inline std::shared_ptr<const gpu::FixedPixelProgram> CaptureNativeFixedPixels(const gpu::State& state,bool supported){
    if(!supported)return {};
    return CaptureRequiredFixedPixels(state);
}
} // namespace xdk
