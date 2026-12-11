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
// Carried forward from the project's bundled runtime/gpu/sampler.h.
#pragma once
#include <array>
#include <cstdint>

namespace gpu {
enum class SamplerAddress : uint32_t { Wrap, Mirror, Clamp, Border, ClampWithBorder };
enum class SamplerCompare : uint32_t {
  Never,
  Less,
  Equal,
  LessEqual,
  Greater,
  NotEqual,
  GreaterEqual,
  Always
};
enum SamplerFlags : uint32_t {
  kSamplerMinLinear = 1,
  kSamplerMagLinear = 2,
  kSamplerMipLinear = 4,
  kSamplerMipEnabled = 8,
  kSamplerClampUnitU = 16,
  kSamplerClampUnitV = 32,
  // The console's convolution filters. The pixel shader takes the taps; the sampler itself is linear, LOD 0.
  kSamplerQuincunx = 64,
  kSamplerGaussian = 128,
};

// Native sampling description. No console state indexes, packed colors, or
// source GPU commands. Unit-coordinate clamp permission is explicit: callers
// may retain wrapping even when coordinates happen to fit the unit square.
struct SamplerState {
  SamplerAddress address_u = SamplerAddress::Wrap;
  SamplerAddress address_v = SamplerAddress::Wrap;
  SamplerAddress address_w = SamplerAddress::Wrap;
  uint32_t flags = 0;
  uint32_t max_anisotropy = 1;
  float mip_bias = 0, min_lod = 0, max_lod = 0;
  std::array<float, 4> border{};
  SamplerCompare comparison = SamplerCompare::Always;
};
static_assert(sizeof(SamplerState) == 52);

inline constexpr uint32_t kSamplerSpatialLinear = kSamplerMinLinear | kSamplerMagLinear;

inline bool UsesSamplingBorder(const SamplerState& state, SamplerAddress address) noexcept {
  return address == SamplerAddress::Border ||
         (address == SamplerAddress::ClampWithBorder && (state.flags & kSamplerSpatialLinear));
}
} // namespace gpu
