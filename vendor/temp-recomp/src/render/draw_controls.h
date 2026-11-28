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
#include <type_traits>

namespace gpu {
// Named draw inputs, independent of source GPU command numbers. API-level enum
// values and packed ARGB colours remain lossless, including unknown values so
// existing backend fallbacks are preserved. Native callers use these fields and
// State::Mark; only the Xbox boundary maps command methods to them.
struct DrawControls {
    uint32_t alpha_test_enable = 0;
    uint32_t blend_enable = 0;
    uint32_t alpha_function = 0;
    uint32_t alpha_reference = 0;
    uint32_t blend_source = 0;
    uint32_t blend_destination = 0;
    uint32_t blend_color = 0;
    uint32_t blend_operation = 0;
    uint32_t depth_function = 0;
    uint32_t color_write_mask = 0;
    uint32_t depth_write = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t stencil_function = 0;
    uint32_t stencil_reference = 0;
    uint32_t stencil_read_mask = 0;
    uint32_t stencil_depth_fail = 0;
    uint32_t stencil_pass = 0;
    uint32_t shade_mode = 0;
    uint32_t solid_offset_enable = 0;
    uint32_t slope_scale = 0;
    uint32_t depth_offset = 0;
    struct CombinerColors {
        std::array<uint32_t, 8> c0{}, c1{};
        uint32_t final0 = 0, final1 = 0;
    } combiner;
};
static_assert(sizeof(DrawControls) == 156);
static_assert(std::is_trivially_copyable_v<DrawControls> && std::is_standard_layout_v<DrawControls>);
} // namespace gpu
