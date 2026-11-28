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
// Carried forward from runtime/xdk/fragment_state.h.
#pragma once
#include <cstring>
#include "../../render/native_graphics_backend.h"
#include "pipeline_state.h"
#include "inline_bump_environment.h"
#include "../../render/xbox_fragment_values.h"

namespace xdk {
inline void CopyFragmentFloat(uint32_t bits,float& value) { std::memcpy(&value,&bits,sizeof(bits)); }
inline gpu::FragmentState ReadFragmentState(const gpu::State& s, const InlineBumpEnvironment* source_bump = nullptr) {
    gpu::FragmentState f;
    f.fog.enabled = s.rs[gpu::kRsFogEnable];
    f.fog.mode = gpu::FogMode(s.rs[gpu::kRsFogTableMode]);
    CopyFragmentFloat(s.rs[gpu::kRsFogStart],f.fog.start);
    CopyFragmentFloat(s.rs[gpu::kRsFogEnd],f.fog.end);
    CopyFragmentFloat(s.rs[gpu::kRsFogDensity],f.fog.density);
    f.fog.color = temp_recomp::DecodeXboxArgbUnorm(s.rs[gpu::kRsFogColor]);
    f.alpha_test_enabled = s.controls.alpha_test_enable;
    f.alpha_reference_unorm8 = s.controls.alpha_reference & 255;
    f.alpha_compare = DecodeCompare(s.controls.alpha_function);
    f.shadow_compare = DecodeCompare(s.rs[gpu::kRsShadowFunc]);
    f.specular_enabled = s.rs[gpu::kRsSpecularEnable];
    f.texture_factor = temp_recomp::DecodeXboxArgbUnorm(s.rs[gpu::kRsTextureFactor]);
    static_assert(gpu::kTssBumpEnvMat01 == gpu::kTssBumpEnvMat00+1 &&
                  gpu::kTssBumpEnvMat11 == gpu::kTssBumpEnvMat00+2 &&
                  gpu::kTssBumpEnvMat10 == gpu::kTssBumpEnvMat00+3 &&
                  gpu::kTssBumpEnvLScale == gpu::kTssBumpEnvMat00+4 &&
                  gpu::kTssBumpEnvLOffset == gpu::kTssBumpEnvMat00+5);
    for (size_t i = 0; i < 4; ++i) {
        const auto words = std::span(s.tss[i]).subspan<gpu::kTssBumpEnvMat00, 6>();
        const auto bump = source_bump ? source_bump->Decode(i, words)
                                      : temp_recomp::DecodeXboxBumpEnvironment(words);
        f.bump[i] = bump.matrix;
        f.bump_luma[i] = bump.luminance;
    }
    return f;
}
class NativeFragmentSource final : public gpu::FragmentSource {
    gpu::FragmentState prepared_;
    bool published_=false;
public:
    explicit NativeFragmentSource(bool published=false):published_(published) {}
    const gpu::FragmentState& Capture(const gpu::State& s) override {
        if(published_)return s.fragment;
        prepared_ = ReadFragmentState(s);
        return prepared_;
    }
};
} // namespace xdk
