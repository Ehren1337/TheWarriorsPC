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
// Carried forward from runtime/xdk/sampler_state.h.
#pragma once
#include "../../runtime/core/diag.h"
#include "../../render/native_graphics_backend.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace xdk {
// Translate captured XDK words without reading live producer/guest memory.
// The renderer consumes native descriptions; original words remain unchanged.
struct SamplerSourceKey {
  std::array<uint32_t, 11> words{};
  bool operator==(const SamplerSourceKey &) const = default;
};
inline SamplerSourceKey
SamplerKey(const std::array<uint32_t, gpu::kTssCount> &t, uint32_t shadow) {
  return {{t[gpu::kTssAddressU], t[gpu::kTssAddressV], t[gpu::kTssAddressW],
           t[gpu::kTssMagFilter], t[gpu::kTssMinFilter], t[gpu::kTssMipFilter],
           t[gpu::kTssMipLodBias], t[gpu::kTssMaxMipLevel],
           t[gpu::kTssMaxAnisotropy], t[gpu::kTssBorderColor], shadow}};
}
inline gpu::SamplerState DecodeSampler(const SamplerSourceKey &key) {
  using namespace gpu;
  const auto &t = key.words;
  auto address = [](uint32_t v) {
    switch (v) {
    case 2:
      return SamplerAddress::Mirror;
    case 3:
    case 5:
      return SamplerAddress::Clamp;
    case 4:
      return SamplerAddress::Border;
    default:
      return SamplerAddress::Wrap;
    }
  };
  SamplerState s;
  s.address_u = address(t[0]);
  s.address_v = address(t[1]);
  s.address_w = address(t[2]);
  s.flags = (t[4] >= 2 ? kSamplerMinLinear : 0u) |
            (t[3] >= 2 ? kSamplerMagLinear : 0u) |
            (t[5] == 2 ? kSamplerMipLinear : 0u) |
            (t[5] ? kSamplerMipEnabled : 0u) |
            (t[0] == 1 ? kSamplerClampUnitU : 0u) |
            (t[1] == 1 ? kSamplerClampUnitV : 0u);
  s.max_anisotropy = t[4] == 3 || t[3] == 3 ? std::max(t[8], 1u) : 1;
  std::memcpy(&s.mip_bias, &t[6], 4);
  s.min_lod = float(t[7]);
  s.max_lod = t[5] ? std::numeric_limits<float>::max() : s.min_lod;
  s.border[0] = ((t[9] >> 16) & 255) / 255.0f;
  s.border[1] = ((t[9] >> 8) & 255) / 255.0f;
  s.border[2] = (t[9] & 255) / 255.0f;
  s.border[3] = (t[9] >> 24) / 255.0f;
  static constexpr uint8_t swap[8] = {0, 4, 2, 6, 1, 5, 3, 7};
  const uint32_t cmp = t[10] >= 0x200 && t[10] <= 0x207 ? t[10] - 0x200 : 7;
  s.comparison = SamplerCompare(swap[cmp]);
  return s;
}
class SamplerCache {
  SamplerSourceKey key_{};
  bool valid_ = false;

public:
  bool Update(const std::array<uint32_t, gpu::kTssCount> &t, uint32_t shadow,
              gpu::SamplerState &out) {
    static_assert(gpu::kTssAddressU==0 && gpu::kTssMaxAnisotropy==8);
    if (valid_ && key_.words[10]==shadow && key_.words[9]==t[gpu::kTssBorderColor] &&
        !std::memcmp(key_.words.data(),t.data(),9*sizeof(uint32_t)))
      return false;
    auto key = SamplerKey(t, shadow);
    out = DecodeSampler(key);
    key_ = key;
    valid_ = true;
    return true;
  }
};
// Preparation follows the exact recorded state. Sampler setters can publish
// after a producer-side refresh; deriving from the consumer snapshot prevents
// a prepared sampler from lagging behind those captured words.
class NativeSamplerSource final : public gpu::SamplerSource {
  std::array<SamplerCache, 4> caches_{};
  bool initial_ = true;
  bool prepared_ = false;
  static bool Touched(const gpu::State &state, const void *p, size_t bytes,
                      const gpu::StateChanges &changed) {
    const size_t off = size_t(static_cast<const uint8_t *>(p) -
                              reinterpret_cast<const uint8_t *>(&state));
    const size_t first = off / gpu::State::kBlock;
    const size_t last = (off + bytes - 1) / gpu::State::kBlock;
    for (size_t word = first/64; word <= last/64; ++word) {
      const size_t lo = word == first/64 ? first%64 : 0;
      const size_t hi = word == last/64 ? last%64 : 63;
      if (changed[word] & ((~uint64_t(0) << lo) & (~uint64_t(0) >> (63-hi)))) return true;
    }
    return false;
  }

public:
  explicit NativeSamplerSource(bool prepared=false):prepared_(prepared) {}

  // The source publisher always supplies the complete raw sampler inputs.
  // Return whether it decoded any key, including different raw encodings
  // that yield equal native descriptors.
  bool CaptureSource(const gpu::State& state, gpu::SamplerArray& output, uint8_t stages) {
    const auto shadow = state.rs[gpu::kRsShadowFunc];
    bool decoded = false;
    for (size_t stage = 0; stage < output.size(); ++stage) {
      if (!(stages & (1u << stage))) continue;
      if (!caches_[stage].Update(state.tss[stage], shadow, output[stage])) continue;
      decoded = true;
      if (diag::Perf()) ++gpu::g_perf_sampler_prepares;
    }
    initial_ = false;
    return decoded;
  }

  void Capture(const gpu::State &state, const gpu::StateChanges *changed,
               gpu::SamplerArray &output) override {
    if(prepared_){output=state.samplers;return;}
    const auto* first = reinterpret_cast<const uint8_t*>(&state.rs[gpu::kRsShadowFunc]);
    const auto* end = reinterpret_cast<const uint8_t*>(&state.tss) + sizeof(state.tss);
    if (!initial_ && changed && !Touched(state, first, size_t(end-first), *changed)) return;
    const bool shadow =
        !changed || Touched(state, &state.rs[gpu::kRsShadowFunc], 4, *changed);
    for (size_t i = 0; i < 4; ++i)
      if (initial_ || shadow ||
          Touched(state, &state.tss[i], sizeof(state.tss[i]), *changed))
        if (caches_[i].Update(state.tss[i], state.rs[gpu::kRsShadowFunc],
                              output[i]) &&
            diag::Perf())
          ++gpu::g_perf_sampler_prepares;
    initial_ = false;
  }
};

} // namespace xdk
