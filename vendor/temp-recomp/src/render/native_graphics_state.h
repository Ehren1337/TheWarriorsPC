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
// Carried forward from the projectâ€™s bundled runtime/gpu/state.h.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "draw_controls.h"
#include "xbox_vertex_instructions.h"
#include "vertex_layout.h"
#include "native_vertex_memory.h"
#include "native_sampler.h"
#include "native_palette.h"
#include "native_image.h"
#include "native_surface.h"
#include "native_surface_storage.h"
#include "native_pipeline_state.h"
#include "xbox_pixel_combiner.h"
#include "xbox_fixed_pixel.h"
#include "fragment_state.h"
#include "transforms.h"
#include "lighting.h"
#include "pixel_controls.h"

// Everything the title handed to the XDK Direct3D API, as the API defines it. The renderer translates
// this to D3D12; nothing here models the console's GPU.
namespace gpu {

// D3DRS indices of the XDK 5849 build this title links, taken from its own tables
enum : uint32_t {
    kRsDeferredFirst = 92,
    kRsFogEnable = 92,
    kRsFogTableMode = 93,
    kRsFogStart = 94,
    kRsFogEnd = 95,
    kRsFogDensity = 96,
    kRsRangeFogEnable = 97,
    kRsWrap0 = 98,
    kRsLighting = 102,
    kRsSpecularEnable = 103,
    kRsLocalViewer = 104,
    kRsColorVertex = 105,
    kRsSpecularMaterialSource = 110,
    kRsDiffuseMaterialSource = 111,
    kRsAmbientMaterialSource = 112,
    kRsEmissiveMaterialSource = 113,
    kRsAmbient = 115,
    kRsPointSize = 116,
    kRsPointSizeMin = 117,
    kRsPointSpriteEnable = 118,
    kRsPointScaleEnable = 119,
    kRsPointScaleA = 120,
    kRsPointScaleB = 121,
    kRsPointScaleC = 122,
    kRsPointSizeMax = 123,
    kRsPresentationInterval = 127,
    kRsComplexFirst = 136,
    kRsPsTextureModes = 136,
    kRsVertexBlend = 137,
    kRsFogColor = 138,
    kRsFillMode = 139,
    kRsBackFillMode = 140,
    kRsTwoSidedLighting = 141,
    kRsNormalizeNormals = 142,
    kRsZEnable = 143,
    kRsStencilEnable = 144,
    kRsStencilFail = 145,
    kRsFrontFace = 146,
    kRsCullMode = 147,
    kRsTextureFactor = 148,
    kRsZBias = 149,
    kRsLogicOp = 150,
    kRsEdgeAntiAlias = 151,
    kRsMultiSampleAntiAlias = 152,
    kRsMultiSampleMask = 153,
    kRsMultiSampleMode = 154,
    kRsMultiSampleRenderTargetMode = 155,
    kRsShadowFunc = 156,
    kRsLineWidth = 157,
    kRsSampleAlpha = 158,
    kRsDxt1NoiseEnable = 159,
    kRsYuvEnable = 160,
    kRsOcclusionCullEnable = 161,
    kRsStencilCullEnable = 162,
    kRsRopZCmpAlwaysRead = 163,
    kRsRopZRead = 164,
    kRsDoNotCullUncompressed = 165,
    kRsMax = 166,
};

// texture stage state indices
enum : uint32_t {
    kTssAddressU = 0, kTssAddressV, kTssAddressW, kTssMagFilter, kTssMinFilter, kTssMipFilter, kTssMipLodBias,
    kTssMaxMipLevel, kTssMaxAnisotropy, kTssColorKeyOp, kTssColorSign, kTssAlphaKill, kTssColorOp, kTssColorArg0,
    kTssColorArg1, kTssColorArg2, kTssAlphaOp, kTssAlphaArg0, kTssAlphaArg1, kTssAlphaArg2, kTssResultArg,
    kTssTextureTransformFlags, kTssBumpEnvMat00, kTssBumpEnvMat01, kTssBumpEnvMat11, kTssBumpEnvMat10,
    kTssBumpEnvLScale, kTssBumpEnvLOffset, kTssTexCoordIndex, kTssBorderColor, kTssColorKeyColor, kTssCount = 32
};

struct VertexShader {
    std::shared_ptr<const VertexLayout> native_layout; // immutable PC input description
    std::shared_ptr<const VertexProgram> native_program; // immutable owner, no synthetic shader handle
    uint32_t handle = 0;       // guest handle, record address | 1
    std::vector<uint32_t> decl;
    std::vector<uint32_t> program;  // 4 dwords per instruction
    uint32_t program_type = 0;      // 0x2078 vertex, 0x7378 state, 0x7778 read/write
    uint64_t hash = 0;
    // stream layout parsed from the declaration: register -> stream, offset, type
    struct Input {
        int stream = -1;
        uint32_t offset = 0;
        uint32_t type = 0;  // D3DVSDT
    };
    std::array<Input, 16> inputs{};
    std::array<uint32_t, 16> stream_stride{};  // bytes consumed per stream by the declaration
    std::vector<std::pair<uint32_t, std::array<float, 4>>> constants;  // D3DVSD_CONST tokens
};

struct PixelShader {
    uint32_t handle = 0;
    uint32_t def[0xF0 / 4] = {};  // D3DPIXELSHADERDEF
    std::shared_ptr<const PixelCombinerProgram> native_combiner; // immutable through queued consumption
};

struct Viewport {
    uint32_t x = 0, y = 0, w = 640, h = 480;
    float min_z = 0, max_z = 1;
};

struct Surface {
    uint32_t header = 0;  // guest D3DSurface
    uint32_t data = 0, format = 0, size = 0;
    SurfaceDescription native;
    SurfaceStorage storage;
};
inline bool SurfaceBound(const Surface&s){return SurfaceDescribed(s.native)||s.header;}
// A console surface at address 0 has no memory: depth-only passes bind such a colour surface with colour writes off.
// The renderer binds no target for it.
inline bool SurfaceMemoryless(const Surface&s){return s.header&&!s.data&&!SurfaceDescribed(s.native);}
inline uint32_t SurfaceResource(const Surface&s){return SurfaceDescribed(s.native)?s.native.resource:s.header;}

// Storage pixels of the bound target for one pixel of the viewport, clips and vertices: above 1 when it holds
// several samples a pixel side by side.
struct SampleScale {
    uint8_t x = 1, y = 1;
    bool operator==(const SampleScale&) const = default;
};

// Raster coverage is independent of the vertex viewport and target storage.
struct SurfaceClip {
    uint32_t x=0,y=0,w=0,h=0;
    bool enabled=false;
    SampleScale samples; // not part of the clip; here its bytes cost State none
    bool operator==(const SurfaceClip&)const=default;
};

struct State;
// Sees one State's writes, after each Mark, while it is installed in g_state_write_observer: the plain device
// records what a title's calls write between D3DDevice_BeginPushBuffer and EndPushBuffer (native_push_recording.h).
struct StateWriteObserver {
    const State* state = nullptr;
    virtual void Written(size_t offset, size_t bytes) = 0;

protected:
    ~StateWriteObserver() = default;
};
inline std::atomic<StateWriteObserver*> g_state_write_observer{nullptr};

struct State {
    PixelTextureModes pixel_texture;      // native operations, captured when source mode state changes
    DrawControls controls;                // native named inputs; no GPU method-indexed table
    std::array<uint32_t, kRsMax> rs{};     // deferred and complex render states by D3DRS
    std::array<std::array<uint32_t, kTssCount>, 4> tss{};
    PipelineState pipeline;              // native applications supply these descriptions directly
    PipelineDynamicState pipeline_dynamic;
    std::array<SamplerState, 4> samplers{};  // prepared native descriptions
    std::array<uint32_t, 4> textures{};    // guest D3DBaseTexture pointers
    std::array<uint32_t, 4> palettes{};    // guest D3DPalette pointers, the colours of the stage's P8 texture
    std::array<PaletteView, 4> palette_views{}; // native captured colour-table inputs
    std::array<ImageView,4> images{}; // native image descriptions and borrowed content
    using Stream=VertexStream;
    std::array<Stream, 16> streams{};
    uint32_t index_buffer = 0, index_data = 0, base_vertex = 0;
    uint32_t vs_handle = 0;  // programmable when bit 0 set, otherwise an FVF
    std::shared_ptr<VertexShader> vs;
    std::shared_ptr<PixelShader> ps;
    std::shared_ptr<const FixedPixelProgram> fixed_pixel; // immutable stage inputs, retained by queued consumption
    std::array<std::array<float, 4>, 192> vsc{};  // hardware order: D3D register + 96
    std::array<std::array<float, 4>, 16> psc{};
    Viewport viewport;
    Surface rt, zs;
    uint32_t scissor_count = 0;
    uint32_t scissor_exclusive = 0; // native exclusion of the rectangle union
    std::array<uint32_t, 4 * 8> scissors{};
    SurfaceClip surface_clip;
    // fixed function
    TransformState transforms;  // compact native matrix inputs
    Material material;
    std::array<Light,8> lights{};  // native typed light parameters
    uint32_t light_enable = 0;                         // bit per light
    float ss_offset_x = 0, ss_offset_y = 0;
    float zscale = 16777215.0f;  // depth buffer units per 1.0
    FragmentState fragment;  // native fragment constants; captured and marked like other plain state
    FixedVertexControls fixed_vertex;  // native lighting/texture-coordinate choices
    PixelControls pixel_controls;  // native interpolation,back-face color and alpha kill

    // Not API state, and kept last: the render thread's recorder sends the plain data before it. A bit per 64 byte
    // block of this State, set by whoever writes the block, so the recorder compares only the blocks written since its
    // last command with what it sent (render_thread.cpp, SendState). A writer marks after writing; a State made, copied
    // or assigned whole has every block marked. A mark is an atomic or: the setters that take no device lock may run on
    // another guest thread than the draws, and the old full compare lost no write that way, so neither may two marks of
    // one word. The recorder takes a word with an exchange, so a mark made while it runs stays for its next command.
    // XBE_STATE_VERIFY=1 logs a change no mark covered.
    static constexpr size_t kBlock = 64, kDirtyWords = 3;
    struct Dirty {
        std::array<std::atomic<uint64_t>, kDirtyWords> words;
        Dirty() { All(); }
        Dirty(const Dirty&) { All(); }
        Dirty& operator=(const Dirty&) {
            All();
            return *this;
        }
        void All() {
            for (auto& w : words) w.store(~0ull, std::memory_order_release);
        }
    };
    mutable Dirty dirty;

    // n bytes at p, inside this State, were written
    void Mark(const void* p, size_t n) const {
        if (!n) return;
        size_t at = size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(this));
        size_t first = at / kBlock, last = (at + n - 1) / kBlock;
        for (size_t w = first / 64; w <= last / 64; w++) {
            size_t lo = w == first / 64 ? first % 64 : 0, hi = w == last / 64 ? last % 64 : 63;
            dirty.words[w].fetch_or((~0ull << lo) & (~0ull >> (63 - hi)), std::memory_order_release);
        }
        if (auto* observer = g_state_write_observer.load(std::memory_order_acquire); observer && observer->state == this)
            observer->Written(at, n);
    }
};
inline bool HasNativeVertexProgram(const State& s){return s.vs&&bool(s.vs->native_program);}
inline bool UsesProgrammableVertexShader(const State& s){
    return HasNativeVertexProgram(s)||((s.vs_handle&1)&&s.vs&&!s.vs->program.empty());
}
inline bool HasNativePixelCombiner(const State& s){return s.ps&&bool(s.ps->native_combiner);}
inline bool HasNativeVertexLayout(const State& s){return s.vs&&bool(s.vs->native_layout);}
inline bool UsesVertexLayout(const State& s){return HasNativeVertexLayout(s)||HasNativeVertexProgram(s)||(s.vs_handle&1);}

static_assert(offsetof(State, dirty) <= State::kDirtyWords * 64 * State::kBlock, "Every published State field needs a dirty bit; the trailing dirty tracker is not published");

}  // namespace gpu
