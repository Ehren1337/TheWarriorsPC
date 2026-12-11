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
// Carried forward from the project's bundled runtime/gpu/sampler_d3d12.h.
#pragma once
#include "native_sampler.h"
#include <algorithm>
#include <d3d12.h>

namespace gpu {
// A unit-coordinate scan cannot change a descriptor when neither address
// axis permits a different clamp mode. This uses integer metadata only.
inline bool UnitCoordinatesAffectSampler(const SamplerState&s)noexcept{
 return ((s.flags&kSamplerClampUnitU)&&s.address_u!=SamplerAddress::Clamp)||
        ((s.flags&kSamplerClampUnitV)&&s.address_v!=SamplerAddress::Clamp);
}
inline D3D12_SAMPLER_DESC NativeStageSampler(const SamplerState &s, bool shadow,
                                             uint32_t levels, bool clamp,
                                             uint32_t forced_aniso) {
  D3D12_SAMPLER_DESC out{};
  auto linear = [&](uint32_t bit) { return (s.flags & bit) != 0; };
  out.Filter = D3D12_FILTER((linear(kSamplerMinLinear) ? 1u << 4 : 0) |
                            (linear(kSamplerMagLinear) ? 1u << 2 : 0) |
                            (linear(kSamplerMipLinear) ? 1u : 0));
  uint32_t an = s.max_anisotropy;
  const bool clamp_border = s.address_u == SamplerAddress::ClampWithBorder ||
                            s.address_v == SamplerAddress::ClampWithBorder ||
                            s.address_w == SamplerAddress::ClampWithBorder;
  if (forced_aniso && linear(kSamplerMinLinear) && linear(kSamplerMipEnabled) &&
      levels > 1 && !shadow && !clamp_border)
    an = forced_aniso;
  if (an > 1) {
    out.Filter = D3D12_FILTER_ANISOTROPIC;
    out.MaxAnisotropy = std::min(an, 16u);
  }
  auto address = [&](SamplerAddress a) {
    if (a == SamplerAddress::ClampWithBorder)
      a = UsesSamplingBorder(s, a) ? SamplerAddress::Border : SamplerAddress::Clamp;
    return D3D12_TEXTURE_ADDRESS_MODE(uint32_t(a) + 1);
  };
  out.AddressU =
      address(clamp && linear(kSamplerClampUnitU) ? SamplerAddress::Clamp
                                                  : s.address_u);
  out.AddressV =
      address(clamp && linear(kSamplerClampUnitV) ? SamplerAddress::Clamp
                                                  : s.address_v);
  out.AddressW = address(s.address_w);
  out.MipLODBias = s.mip_bias;
  out.MinLOD = s.min_lod;
  out.MaxLOD = s.max_lod;
  std::copy(s.border.begin(), s.border.end(), out.BorderColor);
  if (shadow) {
    out.Filter = linear(kSamplerMinLinear) || linear(kSamplerMagLinear)
                     ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                     : D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
    out.ComparisonFunc = D3D12_COMPARISON_FUNC(uint32_t(s.comparison) + 1);
    out.MaxAnisotropy = 0;
  }
  return out;
}
} // namespace gpu
