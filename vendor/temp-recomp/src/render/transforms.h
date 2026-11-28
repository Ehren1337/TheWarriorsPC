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
#include <cstddef>
#include <type_traits>

namespace gpu {
using Matrix4 = std::array<float, 16>;

// Row-major matrices. Native callers name inputs directly; source API numbers
// belong to the boundary adapter. Keep all four world inputs for API readback
// and future vertex blending; the current fixed shader consumes world[0].
struct TransformState {
    Matrix4 view{}, projection{};
    std::array<Matrix4, 4> texture{}, world{};
};
static_assert(std::is_trivially_copyable_v<TransformState> && std::is_standard_layout_v<TransformState>);
static_assert(sizeof(Matrix4) == 64 && sizeof(TransformState) == 10 * sizeof(Matrix4));
static_assert(offsetof(TransformState, projection) == sizeof(Matrix4));
static_assert(offsetof(TransformState, texture) == 2 * sizeof(Matrix4));
static_assert(offsetof(TransformState, world) == 6 * sizeof(Matrix4));
}  // namespace gpu
