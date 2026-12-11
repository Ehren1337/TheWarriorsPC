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
// Carried forward from runtime/xdk/inline_surface_pair.h.
#pragma once
#include "inline_surface_clip.h"
#include "inline_window_clip.h"
#include "surface_sample_scale.h"
#include "../../render/xbox_texture_bridge.h"
#include <array>
#include <span>
#include <stdexcept>
namespace xdk {
struct InlineSurfacePair {gpu::TextureDesc color,depth;};
// Complete zero-origin, single-sample linear BGRA8/Z24S8 declaration.
// Clip size and the two row pitches come from this record, not stale API headers.
// Swizzled, offset-clip, multisampled and other format contracts still reject.
template<class CheckBacking>
InlineSurfacePair DescribeInlineSurfacePair(const std::array<uint32_t,6>&words,
    uint32_t physical_bytes,uint32_t kernel_bytes,bool dma_changed,
    bool primitive_active,CheckBacking&&backing){
    const uint32_t width=words[0]>>16,height=words[1]>>16;
    const uint32_t cp=words[3]&65535,dp=words[3]>>16;
    const uint64_t ce=uint64_t(cp)*height,de=uint64_t(dp)*height;
    if(dma_changed||primitive_active||(words[0]&65535)||(words[1]&65535)||
       !width||!height||width>=16384||height>=16384||words[2]!=0x128||
       cp<uint64_t(width)*4||dp<uint64_t(width)*4||(cp&63)||(dp&63))
        throw std::invalid_argument("Unsupported inline surface pair layout");
    auto valid=[&](uint32_t at,uint64_t bytes){
        return at>=kernel_bytes&&!(at&63)&&bytes&&bytes<=physical_bytes&&
            uint64_t(at)+bytes<=physical_bytes&&backing(at,uint32_t(bytes));
    };
    if(!valid(words[4],ce)||!valid(words[5],de)||
       (uint64_t(words[4])<uint64_t(words[5])+de&&uint64_t(words[5])<uint64_t(words[4])+ce))
        throw std::invalid_argument("Invalid inline surface pair backing");
    gpu::TextureDesc c,d;
    c.data=words[4];c.format=0x12;c.width=width;c.height=height;c.pitch=cp;c.linear=true;
    d.data=words[5];d.format=0x2e;d.width=width;d.height=height;d.pitch=dp;d.linear=true;
    return {c,d};
}

struct CapturedInlineSurfacePair {
    gpu::Surface color, depth;
};

// Validate both extents under the caller's backing lease before exposing
// either new target to the renderer or to the source state.
template<class Map, class Contains, class Capture>
CapturedInlineSurfacePair CaptureInlineSurfacePair(
    const std::array<uint32_t, 6>& words, uint32_t physical_bytes, uint32_t kernel_bytes,
    bool dma_changed, bool primitive_active, Map&& map, Contains&& contains, Capture&& capture) {
    auto pair = DescribeInlineSurfacePair(words, physical_bytes, kernel_bytes, dma_changed, primitive_active,
        [&](uint32_t at, uint32_t n) { return contains(map(at), n); });
    pair.color.data = map(pair.color.data);
    pair.depth.data = map(pair.depth.data);
    auto color = capture(pair.color, false);
    auto depth = capture(pair.depth, true);
    return {color, depth};
}

inline void PublishInlineSurfacePair(gpu::State& state, const CapturedInlineSurfacePair& pair,
    const std::array<uint32_t, 6>& words, std::span<uint32_t> readback,
    InlineSurfaceClip& surface, InlineWindowClip& window) {
    state.rt = pair.color;
    state.Mark(&state.rt, sizeof(state.rt));
    state.zs = pair.depth;
    state.Mark(&state.zs, sizeof(state.zs));
    PublishSurfaceSamples(state, SurfaceSampleScale(words[2]));
    surface.Write(readback, 0x200, words[0]);
    surface.Write(readback, 0x204, words[1]);
    window.ActivateIfKnown();
}

template<class Require, class Read, class Boundary, class Apply>
bool ConsumeInlineSurfacePair(uint32_t head, uint32_t payload, bool primitive_active,
                             Require&& require, Read&& read, Boundary&& boundary, Apply&& apply) {
    constexpr uint32_t kSurfacePairHeader = (6u << 18) | 0x0200u;
    if (head != kSurfacePairHeader) return false;
    if (primitive_active) throw std::invalid_argument("Surface declaration during a push primitive");
    require(payload, 6 * sizeof(uint32_t));
    std::array<uint32_t, 6> words;
    for (uint32_t i = 0; i < words.size(); ++i) words[i] = read(payload + i * 4);
    boundary("surface pair");
    apply(words);
    return true;
}


} // namespace xdk
