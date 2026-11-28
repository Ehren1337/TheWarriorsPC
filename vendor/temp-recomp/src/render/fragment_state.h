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
#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <type_traits>
#include "native_pipeline_state.h"
#include "fog_state.h"

namespace gpu {
enum class FogMode : uint32_t { VertexFactor, Exponential, ExponentialSquared, Linear };
// Portable shader constants. Colors use RGBA floats; comparisons use native
// enums. Unknown source fog modes remain lossless through the source adapter.
struct FragmentState {
    struct Fog {
        uint32_t enabled = 0;
        FogMode mode = FogMode::VertexFactor;
        float start = 0, end = 0, density = 0;
        std::array<float,4> color{};
    } fog;
    uint32_t alpha_test_enabled = 0, alpha_reference_unorm8 = 0;
    CompareFunction alpha_compare = CompareFunction::Always;
    CompareFunction shadow_compare = CompareFunction::Always;
    uint32_t specular_enabled = 0;
    std::array<float,4> texture_factor{};
    std::array<std::array<float,4>,4> bump{};
    std::array<std::array<float,2>,4> bump_luma{};
    // Suffix keeps all prior fields at their original offsets. Coefficient
    // values reuse start/end/density only when the equation explicitly says so.
    FogEquation fog_equation=FogEquation::ApiParameters;
    FogInput fog_input=FogInput::PlanarDepth;
    FogFinal fog_final=FogFinal::Inherit;
    uint8_t fog_reserved=0;
};
static_assert(offsetof(FragmentState::Fog,end)==offsetof(FragmentState::Fog,start)+sizeof(float));
static_assert(offsetof(FragmentState::Fog,density)==offsetof(FragmentState::Fog,start)+2*sizeof(float));
static_assert(offsetof(FragmentState,fog_equation)==168 && sizeof(FragmentState)==172);
static_assert(std::is_trivially_copyable_v<FragmentState> && std::is_standard_layout_v<FragmentState>);
} // namespace gpu
