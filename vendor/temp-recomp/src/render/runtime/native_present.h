// Native GPU display. Caller owns serialized context and completed source view.
#pragma once
#include "plume_render_interface.h"
#include "display_gamma.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
class NativePresent {
    template<class T> using Ref=Microsoft::WRL::ComPtr<T>;
    plume::RenderDevice *device;
    ID3D11DeviceContext *context;
    std::unique_ptr<plume::RenderCommandQueue> queue;
    std::unique_ptr<plume::RenderSwapChain> swap;
    HWND window=nullptr;bool initialized=false,prepared=false;
    Ref<ID3D11VertexShader> vs;Ref<ID3D11PixelShader> ps;
    Ref<ID3D11Buffer> constants,gammaConstants;
    bool gammaActive=false;
    Ref<ID3D11SamplerState> point,linear;
    Ref<ID3D11RasterizerState> raster;
    Ref<ID3D11RenderTargetView> output;
    void initialize();
public:
    uint64_t frames=0,occluded=0,backbufferBytes=0;
    NativePresent(plume::RenderDevice *d,ID3D11DeviceContext *c):device(d),context(c){}
    // Single-mip BGRA8 array view with one exposed layer; no source retention.
    // Invalid inputs or unsupported bound SO/UAV/class instances return false.
    // Draw bindings restored before Present, including failures. No CPU pixels.
    bool draw(ID3D11ShaderResourceView *source,unsigned w,unsigned h,unsigned opaque,
                HWND target,unsigned smooth);
    // Serialized renderer-owner update; invalid input leaves prior ramp intact.
    // Identity bypasses lookup/quantization. One 1 KiB CB is reused by display.
    bool set_gamma(const TempDisplayGamma *gamma);
    uint32_t gamma_payload_bytes() const {return gammaConstants?1024:0;}
    bool present();
    ID3D11Texture2D *backbuffer() const; // Borrowed, serialized inspection only.
};
