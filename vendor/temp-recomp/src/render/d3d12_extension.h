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
// Carried forward from the project's bundled runtime/gpu/ext.h.
#pragma once
// A game's additions to the D3D12 renderer: hooks at fixed points of the console path, none of which run without one
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "native_shader_state.h"
#include "native_graphics_state.h"
#include "xbox_texture_bridge.h"
#include "native_surface_memory.h"
#include "d3d12_srv_source.h"

namespace temp_recomp { class PhysicalAllocationLifetime; }

namespace gpu {

// a console surface the renderer draws into
struct Target {
    Microsoft::WRL::ComPtr<ID3D12Resource> res;
    temp_recomp::D3D12SrvSource srv_source,feedback_srv_source;
    bool depth = false;
    uint8_t depth_bits = 24; // Guest depth bits, independent of the D3D12 resource format.
    DXGI_FORMAT depth_storage = DXGI_FORMAT_R24G8_TYPELESS;
    uint32_t gw = 0, gh = 0, w = 0, h = 0;
    float dx = 0;  // guest x the console's frame starts at inside this one: half the ultrawide extra width
    uint32_t view = 0;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    uint32_t data = 0, bytes = 0;
    const SurfaceMemorySource* memory_source = nullptr;
    SurfaceCpuBacking captured_memory;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    uint32_t input_backing_generation=0;
#endif
    bool native_memory = false;
    uint64_t epoch = 0, sig = 0;  // last lock seen, guest memory as last matched
    bool drawn = false;           // the GPU wrote it since the last readback
    bool scanout_seed_pending = false;
    std::vector<uint8_t> read;    // what Sync left in guest memory
    Microsoft::WRL::ComPtr<ID3D12Resource> fb;  // copy read by draws that sample the target they render to, or a depth buffer's bytes
    D3D12_RESOURCE_STATES fb_state = D3D12_RESOURCE_STATE_COPY_DEST;
    // its average over each console pixel, read by draws that shrink an upscaled target, made from res down_from
    Microsoft::WRL::ComPtr<ID3D12Resource> down;
    D3D12_RESOURCE_STATES down_state = D3D12_RESOURCE_STATE_COPY_DEST;
    temp_recomp::D3D12SrvSource down_srv_source;
    ID3D12Resource* down_from = nullptr;
    // its bytes as signed normalized values while a draw with a signed blend equation writes them
    Microsoft::WRL::ComPtr<ID3D12Resource> signed_copy;
    D3D12_RESOURCE_STATES signed_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    DXGI_FORMAT fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    float range = 1;         // colour held divided by it until the extension resolves the target
    uint64_t tag = ~0ull;    // the extension's
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> mirror_lifetime;
};

// what the renderer lends an extension, on the render thread
class Context {
public:
    virtual ID3D12Device* Device() = 0;
    virtual ID3D12GraphicsCommandList* List() = 0;
    virtual void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) = 0;
    virtual void Release(Microsoft::WRL::ComPtr<ID3D12Resource> r) = 0;  // once the GPU is past this frame
    virtual D3D12_CPU_DESCRIPTOR_HANDLE View(const Target& t) = 0;       // a colour target's RTV
    virtual void Unbind() = 0;                                           // the next draw binds its targets again
    virtual ID3D12Resource* Feedback(Target& t) = 0;                     // a copy of t to read while drawing to it
    // src over the bound viewport; taps per axis, colour times mul
    virtual void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], bool gamma, bool alpha, uint32_t taps, float mul,
                      DXGI_FORMAT rtv) = 0;
    // a full screen pass: hlsl holds vs and entry, src is t0 to t2, p is b1, blend >= 0 blends by that factor
    virtual void Pass(const char* hlsl, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h,
                      ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend) = 0;
    virtual void Capture(Target& t, const char* tag, float mul) = 0;  // Insert: saves t as NNNN_tag_data
    virtual float Scale() const = 0;                                  // render scale
    virtual void GuestSize(uint32_t& w, uint32_t& h) const = 0;       // the title's back buffer
    virtual uint64_t Presents() const = 0;
};

class Extension {
public:
    virtual ~Extension() = default;
    virtual const ShaderHooks* Shaders() const { return nullptr; }
    // settings at init and each present; true remakes every target
    virtual bool Settings() { return false; }
    // after Init, and after the targets were dropped for a remake
    virtual void Reset(Context&) {}
    // a surface looked up as a target: false leaves it unbound, key picks another copy of it
    virtual bool TargetKey(const Surface&, bool /*depth*/, uint64_t& /*key*/) { return true; }
    // a new target: scale from the render scale, fmt of a colour target
    virtual void MakeTarget(const Surface&, bool /*depth*/, uint32_t /*gw*/, uint32_t /*gh*/, float& /*scale*/, DXGI_FORMAT& /*fmt*/) {}
    virtual void BeginDraw(const State&) {}
    virtual void EndDraw() {}
    // targets bound for a draw; true binds them again
    virtual bool Bound(Context&, const State&, Target* /*rt*/, Target* /*ds*/, bool /*pretransformed*/) { return false; }
    // stage samples surface data: key picks the copy, k its texels per render scale texel, box allows the spread taps
    virtual void Sample(uint32_t /*data*/, bool /*depth*/, int /*stage*/, uint64_t& /*key*/, float& /*k*/, bool& /*box*/) {}
    // bound: the target, or a texture with the flags Decoded gave it
    virtual void Sampled(const TextureDesc&, const Target*, uint8_t /*flags*/, TexInfo&) {}
    // a texture level decoded for upload
    virtual void Decoded(const TextureDesc&, const FormatInfo&, uint32_t /*face*/, uint32_t /*level*/, const std::vector<uint8_t>& /*px*/,
                         uint32_t /*pitch*/, uint8_t& /*flags*/) {}
    // a draw's constants: the vertex registers as uploaded, DrawConstants::ext; src_blend 1 without blending
    virtual void Constants(float (*/*vsc*/)[4], float* /*ext*/, const Target* /*rt*/, uint32_t /*src_blend*/) {}
    // a target with range other than 1 is read, copied or presented
    virtual void Resolve(Context&, Target&) {}
};

inline std::unique_ptr<Extension> g_extension;

// before the backend is made
inline void SetExtension(std::unique_ptr<Extension> e) {
    g_extension = std::move(e);
    g_shader_hooks = g_extension ? g_extension->Shaders() : nullptr;
}

}  // namespace gpu
