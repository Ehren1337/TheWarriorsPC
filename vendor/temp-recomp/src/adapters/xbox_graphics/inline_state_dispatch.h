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
// Carried forward from runtime/xdk/inline_state_dispatch.h.
// Static source-method routing. Original handlers still validate and publish.
#pragma once
#include "inline_surface_clip.h"
#include "inline_window_clip.h"
#include "inline_clear.h"
#include "inline_fog_state.h"
#include "inline_specular_state.h"
#include "viewport_origin_3925.h"
#include "inline_raster_state.h"
#include "inline_texture_method.h"
#include "inline_pixel_program.h"
#include <array>
#include <span>
#include <stdexcept>
namespace xdk {
// One byte per encoded method. No source values,pointers or title identities
// are cached. Build from the existing recognition predicates in original order.
enum class SourceStateRoute : uint8_t {
    Unhandled,
    SurfaceClip,
    WindowClip,
    Clear,
    Fog,
    Specular,
    FogColor,
    Shadow,
    Raster,
    Texture,
    Pixel,
    Arrays,
    ViewportOrigin
};
inline const std::array<SourceStateRoute, 2048>& SourceStateRoutes() {
    static const auto routes = [] {
        std::array<SourceStateRoute, 2048> out{};
        gpu::DrawControls controls{};
        for (unsigned n = 0; n < out.size(); ++n) {
            const uint32_t m = n * 4;
            if (xdk::InlineSurfaceClip::Method(m)) {
                out[n] = SourceStateRoute::SurfaceClip;
                continue;
            }
            if (xdk::InlineWindowClip::Method(m)) {
                out[n] = SourceStateRoute::WindowClip;
                continue;
            }
            if (xdk::InlineClear::Method(m)) {
                out[n] = SourceStateRoute::Clear;
                continue;
            }
            if (xdk::InlineFogState::Method(m)) {
                out[n] = SourceStateRoute::Fog;
                continue;
            }
            if (xdk::InlineSpecularState::Method(m)) {
                out[n] = SourceStateRoute::Specular;
                continue;
            }
            if (xdk::ViewportOrigin3925::Method(m)) {
                out[n] = SourceStateRoute::ViewportOrigin;
                continue;
            }
            if (m == 0x02a8) {
                out[n] = SourceStateRoute::FogColor;
                continue;
            }
            if (m == 0x1e6c) {
                out[n] = SourceStateRoute::Shadow;
                continue;
            }
            if (xdk::InlineRasterState::Method(m)) {
                out[n] = SourceStateRoute::Raster;
                continue;
            }
            if (xdk::IsInlineTextureMethod(m)) {
                out[n] = SourceStateRoute::Texture;
                continue;
            }
            if ((xdk::InlinePixelProgram::ProgramMethod(m) || xdk::simple::NativeField(controls, m))) {
                out[n] = SourceStateRoute::Pixel;
                continue;
            }
            if (m >= 0x1720 && m < 0x17a0) {
                out[n] = SourceStateRoute::Arrays;
                continue;
            }
        }
        return out;
    }();
    return routes;
}
inline SourceStateRoute RouteSourceState(const std::array<SourceStateRoute, 2048>& routes, uint32_t head,
                                         uint32_t method) noexcept {
    // Incrementing packets may run beyond the encoded method range. Preserve
    // their original unhandled behavior instead of masking/wrapping the method.
    return !(head & 0xe000) && method < 0x2000 && !(method & 3) ? routes[method / 4]
                                                                : SourceStateRoute::Unhandled;
}
static_assert(sizeof(std::array<SourceStateRoute, 2048>) == 2048);
// Reuse the binding's device state and source readback. Texture image ownership
// and vertex-stream services still come from the live binding.
template <class Textures, class VertexInputs> struct SourceStateEffects {
    const std::array<SourceStateRoute, 2048>& routes;
    gpu::State& native;
    std::span<uint32_t, simple::kWordCount> readback;
    InlineSurfaceClip& surface_clip;
    InlineWindowClip& window_clip;
    InlineClear& clear;
    InlineFogState& fog;
    InlineSpecularState& specular;
    ViewportOrigin3925& viewport_origin;
    InlineRasterState& raster;
    InlinePixelProgram& pixel;
    Textures& textures;
    VertexInputs& vertex_inputs;

    // Preserve the original inlined per-word dispatch in the command walker.
    template <bool Older, class SubmitClear, class TraceEnabled>
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((always_inline))
#elif defined(_MSC_VER)
    __forceinline
#endif
    bool Write(uint32_t head, uint32_t method, uint32_t value, bool primitive_active,
               SubmitClear submit_clear, TraceEnabled trace_enabled) {
        const auto guard = [primitive_active](const char* message) {
            if (primitive_active) throw std::invalid_argument(message);
        };
        const auto trace_texture_word = [&] {
            // Preserve unconnected texture inputs for diagnostics without
            // claiming that the method executed.
            if (!(head & 0xe000) && method >= 0x1b00 && method < 0x1c00 && trace_enabled())
                readback[method / 4] = value;
        };
        switch (RouteSourceState(routes, head, method)) {
        case SourceStateRoute::SurfaceClip:
            guard("Surface clip changed during an active primitive");
            surface_clip.Write(readback, method, value);
            window_clip.ActivateIfKnown();
            return true;
        case SourceStateRoute::WindowClip:
            guard("Window clip changed during an active primitive");
            window_clip.Write(readback, method, value);
            surface_clip.ActivateIfKnown();
            return true;
        case SourceStateRoute::Clear:
            clear.Apply(readback, method, value, primitive_active, submit_clear);
            return true;
        case SourceStateRoute::Fog:
            guard("Fog state changed during an active primitive");
            fog.Write(method, value);
            readback[method / 4] = value;
            return true;
        case SourceStateRoute::Specular:
            guard("Specular state changed during an active primitive");
            specular.Write(method, value);
            readback[method / 4] = value;
            return true;
        case SourceStateRoute::ViewportOrigin:
            if constexpr (Older) {
                guard("Viewport origin changed during an active primitive");
                viewport_origin.Write(method, value);
            }
            return true;
        case SourceStateRoute::FogColor: {
            guard("Fog colour changed during an active primitive");
            // Hardware words put red in the low byte. Keep native ARGB in
            // the render-state snapshot and preserve the guest CPU table.
            auto& color = native.rs[gpu::kRsFogColor];
            color = (value & 0xff00ff00u) | ((value & 0xffu) << 16) | ((value >> 16) & 0xffu);
            native.Mark(&color, sizeof(color));
            fog.WriteColour(color);
            return true;
        }
        case SourceStateRoute::Shadow: {
            guard("Shadow comparison changed during an active primitive");
            if (value > 7) throw std::invalid_argument("Invalid inline shadow comparison");
            auto& comparison = native.rs[gpu::kRsShadowFunc];
            comparison = value + 0x200u;
            native.Mark(&comparison, sizeof(comparison));
            return true;
        }
        case SourceStateRoute::Raster:
            guard("Raster state changed during an active primitive");
            raster.Write(method, value);
            readback[method / 4] = value;
            return true;
        case SourceStateRoute::Texture:
            guard("Texture state changed during an active primitive");
            textures.Write(readback, method, value);
            return true;
        case SourceStateRoute::Pixel:
            trace_texture_word();
            guard("Pixel state changed during an active primitive");
            return pixel.Write(native, readback, method, value);
        case SourceStateRoute::Arrays:
            // Routed array methods are always outside the diagnostic texture range.
            guard("Source arrays changed during an active primitive");
            vertex_inputs.Write(method, value);
            return true;
        default:
            trace_texture_word();
            return false;
        }
    }
};

inline void PublishSourcePixelAndClips(gpu::State& native, std::span<const uint32_t> readback,
                                       InlinePixelProgram& pixel, InlineSurfaceClip& surface,
                                       InlineWindowClip& window) {
    pixel.Publish(native, readback);
    surface.Publish(native, readback);
    window.Publish(native, readback);
}

} // namespace xdk
