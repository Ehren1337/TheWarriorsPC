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
// Deferred draw state carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "fixed_pixel_source.h"
#include "inline_state_dispatch.h"
#include "inline_vertex_selection.h"
#include "native_draw_state.h"
#include "texture_state_3925.h"
#include "../../render/refresh_texture_stage_words.h"

#include <array>
#include <atomic>
#include <bit>
#include <span>
#include <utility>
#include <vector>

namespace xdk {

template<class Bindings, class SetShader>
void PublishSourceVertexPrograms(Bindings& bindings, InlineVertexSelection& selection, SetShader&& set_shader) {
    const auto factory = [](std::vector<gpu::VertexInstruction>&& code) {
        return gpu::CreateNativeVertexProgram(std::move(code));
    };
    if (selection.Pending()) {
        if (!bindings.Declaration()) return; // Source entry may precede its declaration.
        auto selected = bindings.Select(nullptr, selection.Entry(), factory, selection.Source());
        set_shader(std::move(selected));
        selection.Published();
    }
    if (bindings.PublishFragments(factory)) set_shader(bindings.Selected());
}

struct DeferredDrawTables {
    uint32_t render_state, texture_state, stage_words;
};

struct DeferredDrawState {
    gpu::State& native;
    std::atomic<bool>& fixed_pixel_dirty;
    std::span<const uint32_t> readback;
    InlinePixelProgram& pixel;
    InlineSurfaceClip& surface;
    InlineWindowClip& window;
    const ViewportOrigin3925& origin;
    const InlineRasterState& raster;
    const InlineFogState& fog;
    const InlineSpecularState& specular;
    NativeDrawStatePublisher& publisher;
    const InlineBumpEnvironment* bump = nullptr;
};

// Host supplies guest table access, older CPU-state capture, and the current
// vertex program/layout owner. The same producer still serializes publication.
template<bool Older, class Host>
void PublishDeferredDrawState(DeferredDrawState draw, DeferredDrawTables tables, Host& host) {
    auto& state = draw.native;
    const auto set = [&](auto& field, const auto& value) {
        field = value;
        state.Mark(&field, sizeof(field));
    };
    constexpr uint32_t first = gpu::kRsDeferredFirst * 4;
    constexpr uint32_t bytes = (gpu::kRsComplexFirst - gpu::kRsDeferredFirst) * 4;
    if constexpr (Older) {
        host.Require(tables.texture_state, 4 * tables.stage_words * 4);
        host.CaptureOlderState();
        host.PublishVertexPrograms();
        // The selected native vertex program consumes its shader constants,
        // not CPU fixed-function lights. A later fixed draw refreshes them.
        if (!gpu::HasNativeVertexProgram(state) || host.NeedsCompleteOlderState())
            host.CaptureOlderLighting();
    } else {
        host.Require(tables.render_state + first, bytes);
        host.Require(tables.texture_state, 4 * tables.stage_words * 4);
        host.PublishVertexPrograms();
        host.Refresh(&state.rs[gpu::kRsDeferredFirst], tables.render_state + first, bytes);
    }

    bool texture_changed = draw.fixed_pixel_dirty.load(std::memory_order_relaxed)
        ? draw.fixed_pixel_dirty.exchange(false, std::memory_order_acquire) : false;
    uint8_t sampler_stages = 0;
    for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t source = tables.texture_state + s * tables.stage_words * 4;
        const auto* words = host.TextureWords(source);
        auto* stage = state.tss[s].data();
        if constexpr (Older) {
            if (!MatchesTextureStage3925(stage, words)) {
                sampler_stages |= uint8_t(1u << s);
                if (RefreshTextureStage3925(stage, source, [&](const void* at, uint32_t from, size_t n) {
                    return host.Refresh(at, from, n);
                })) texture_changed = true;
            }
        } else {
            // Sampler changes do not dirty the fixed pixel expressions.
            const auto change = temp_recomp::RefreshTextureStageWords<
                gpu::kTssAlphaKill, gpu::kTssBumpEnvMat00 - gpu::kTssAlphaKill>(
                stage, words, [&](const uint32_t* at, size_t n) { state.Mark(at, n); });
            if (change & 1) sampler_stages |= uint8_t(1u << s);
            texture_changed |= (change & 2) != 0;
        }
    }
    if (texture_changed || !state.fixed_pixel) {
        auto program = CaptureRequiredFixedPixels(state);
        if (program != state.fixed_pixel) set(state.fixed_pixel, program);
    }
    if (!gpu::UsesVertexLayout(state)) {
        const uint32_t handle = Older ? state.vs_handle & ~0x20u : state.vs_handle;
        set(state.vs, host.FixedVertexLayout(handle));
    }
    PublishSourcePixelAndClips(state, draw.readback, draw.pixel, draw.surface, draw.window);
    if constexpr (Older) {
        std::array<float, 2> origin{};
        if (!gpu::UsesProgrammableVertexShader(state) && !state.vs->native_layout->Description().pretransformed)
            origin = draw.origin.Fixed(state.viewport, std::bit_cast<float>(host.DeviceWord(0x500)),
                                        std::bit_cast<float>(host.DeviceWord(0x504)));
        if (std::bit_cast<uint32_t>(state.ss_offset_x) != std::bit_cast<uint32_t>(origin[0]))
            set(state.ss_offset_x, origin[0]);
        if (std::bit_cast<uint32_t>(state.ss_offset_y) != std::bit_cast<uint32_t>(origin[1]))
            set(state.ss_offset_y, origin[1]);
    }
    draw.publisher.CaptureOwned(state, sampler_stages, &draw.raster, &draw.fog, &draw.specular, draw.bump);
}

} // namespace xdk

