// D3D11 extension to Plume. MIT license; see Plume's LICENSE.
#pragma once
#include "plume_render_interface.h"
#include <d3d11.h>

namespace plume {
    // DXBC is appended to RenderShaderFormat in the included Plume source.
    // Shaders are supplied by the caller: Urbz retains its bounded DXBC cache.
    std::unique_ptr<RenderInterface> D3D11CreateRenderInterface(bool warp = false, bool debug = false);
    // Borrow Urbz's existing device/context using COM references. No new GPU
    // allocations or cache; caller serializes access on the rendering thread.
    std::unique_ptr<RenderDevice> D3D11WrapDevice(ID3D11Device *device, ID3D11DeviceContext *context);
    // Interop with an existing renderer: execute in order on its immediate
    // context, retaining bound native state. No deferred context, replay or wait.
    // begin/end are logical boundaries; do not submit this list to a queue.
    std::unique_ptr<RenderCommandList> D3D11CreateImmediateCommandList(RenderDevice *device);
    void D3D11CopyNativeTextureRegion(RenderCommandList *commands,ID3D11Texture2D *dst,uint32_t dstSub,
        uint32_t x,uint32_t y,uint32_t z,ID3D11Texture2D *src,uint32_t srcSub,const D3D11_BOX *box);
    std::unique_ptr<RenderBuffer> D3D11WrapBuffer(RenderDevice *device, ID3D11Buffer *buffer);
    std::unique_ptr<RenderTexture> D3D11WrapTexture2D(RenderDevice *device, ID3D11Texture2D *texture, RenderFormat viewFormat);
    ID3D11Device *D3D11GetDevice(const RenderDevice *device);
    ID3D11DeviceContext *D3D11GetContext(const RenderDevice *device);
    ID3D11Buffer *D3D11GetBuffer(const RenderBuffer *buffer);
    ID3D11Texture2D *D3D11GetTexture2D(const RenderTexture *texture);
}
