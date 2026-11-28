// RenderDoc-style call arguments and bound state, without resource copies/replay.
// Independent implementation; see research/ARCHITECTURE.md#graphics for context.
#include "draw_state.h"
#include <wrl/client.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
using Microsoft::WRL::ComPtr;
namespace {
struct Text {
    char *data;uint32_t cap,used=0;bool clipped=false;
    void add(const char *fmt,...) {
        if(!cap||used>=cap-1) {clipped=true;return;}
        va_list args;va_start(args,fmt);
        int n=std::vsnprintf(data+used,cap-used,fmt,args);va_end(args);
        if(n<0 || static_cast<uint32_t>(n)>=cap-used) {used=cap-1;clipped=true;}
        else used+=n;
    }
    DrawDescription finish() {
        const char marker[]="\n[metadata truncated]\n";
        if(clipped && cap>=sizeof(marker)) {
            used=cap-1;std::memcpy(data+used-(sizeof(marker)-1),marker,sizeof(marker)-1);
        }
        if(cap)data[used]=0;
        return {used,clipped?1u:0u};
    }
};
void resource(Text &t,ID3D11Resource *r) {
    if(!r)return;
    D3D11_RESOURCE_DIMENSION dim{};r->GetType(&dim);
    if(dim!=D3D11_RESOURCE_DIMENSION_BUFFER)t.add(" resource=%p dimension=%u",r,static_cast<unsigned>(dim));
    if(dim==D3D11_RESOURCE_DIMENSION_BUFFER) {
        ComPtr<ID3D11Buffer> b;if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&b)))) {
            D3D11_BUFFER_DESC d{};b->GetDesc(&d);t.add(" bytes=%u stride=%u",d.ByteWidth,d.StructureByteStride);
        }
    } else if(dim==D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        ComPtr<ID3D11Texture2D> tex;if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&tex)))) {
            D3D11_TEXTURE2D_DESC d{};tex->GetDesc(&d);
            t.add(" size=%ux%u arrays=%u mips=%u format=%u samples=%u",d.Width,d.Height,d.ArraySize,d.MipLevels,d.Format,d.SampleDesc.Count);
        }
    } else if(dim==D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
        ComPtr<ID3D11Texture1D> tex;if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&tex)))) {
            D3D11_TEXTURE1D_DESC d{};tex->GetDesc(&d);t.add(" size=%u arrays=%u mips=%u format=%u",d.Width,d.ArraySize,d.MipLevels,d.Format);
        }
    } else if(dim==D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
        ComPtr<ID3D11Texture3D> tex;if(SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&tex)))) {
            D3D11_TEXTURE3D_DESC d{};tex->GetDesc(&d);t.add(" size=%ux%ux%u mips=%u format=%u",d.Width,d.Height,d.Depth,d.MipLevels,d.Format);
        }
    }
}
template<class T> void view_resource(Text &t,T *view) {ComPtr<ID3D11Resource> r;view->GetResource(&r);resource(t,r.Get());}
// Every getter AddRef is released, including when output text runs out of space.
void stage(Text &t,const char *name,ID3D11DeviceContext *c,unsigned which) {
    ID3D11Buffer *cb[14]{};ID3D11ShaderResourceView *srv[128]{};ID3D11SamplerState *samplers[16]{};
#define STAGE_CASE(N,S,Type) case N: {ComPtr<ID3D11##Type##Shader> shader;c->S##GetShader(&shader,nullptr,nullptr); \
    t.add("%s shader=%p\n",name,shader.Get());c->S##GetConstantBuffers(0,14,cb); \
    c->S##GetShaderResources(0,128,srv);c->S##GetSamplers(0,16,samplers);break;}
    switch(which) {STAGE_CASE(0,VS,Vertex) STAGE_CASE(1,PS,Pixel) STAGE_CASE(2,GS,Geometry) STAGE_CASE(3,HS,Hull) STAGE_CASE(4,DS,Domain)}
#undef STAGE_CASE
    for(unsigned i=0;i<14;i++)if(cb[i]) {
        t.add("%s CB[%u]=%p",name,i,cb[i]);resource(t,cb[i]);t.add("\n");cb[i]->Release();
    }
    for(unsigned i=0;i<128;i++)if(srv[i]) {
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};srv[i]->GetDesc(&d);
        t.add("%s SRV[%u]=%p view-format=%u view-dimension=%u",name,i,srv[i],d.Format,d.ViewDimension);
        // Preserve all four union words, covering buffer/mip/array/cube ranges.
        uint32_t words[4]{};std::memcpy(words,&d.BufferEx,sizeof(words));
        t.add(" view-range=%u,%u,%u,%u",words[0],words[1],words[2],words[3]);
        view_resource(t,srv[i]);t.add("\n");srv[i]->Release();
    }
    for(unsigned i=0;i<16;i++)if(samplers[i]) {
        D3D11_SAMPLER_DESC d{};samplers[i]->GetDesc(&d);
        t.add("%s sampler[%u]=%p filter=%u address=%u,%u,%u lod=%g,%g bias=%g aniso=%u comparison=%u border=%g,%g,%g,%g\n",
            name,i,samplers[i],d.Filter,d.AddressU,d.AddressV,d.AddressW,d.MinLOD,d.MaxLOD,d.MipLODBias,d.MaxAnisotropy,d.ComparisonFunc,
            d.BorderColor[0],d.BorderColor[1],d.BorderColor[2],d.BorderColor[3]);samplers[i]->Release();
    }
}
}
DrawDescription describe_draw(ID3D11DeviceContext *c,uint64_t frame,uint64_t draw,uint32_t count,int indexed,char *dst,uint32_t cap,const RecompMeshDraw *mesh) {
    if(!c||!dst||!cap)return {0,1};
    Text t{dst,cap};
    t.add("frame=%llu draw=%llu call=%s count=%u instances=%u first=%u base-vertex=%d first-instance=%u\nCPU submission; resource IDs are process-local addresses.\n",
        static_cast<unsigned long long>(frame),static_cast<unsigned long long>(draw),indexed?"DrawIndexedInstanced":"DrawInstanced",count,
        mesh?mesh->instances:1,mesh?mesh->first:0,mesh?mesh->base_vertex:0,mesh?mesh->first_instance:0);
    D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
    ComPtr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);t.add("IA topology=%u layout=%p\n",topology,layout.Get());
    ID3D11Buffer *vb[32]{};UINT strides[32]{},offsets[32]{};c->IAGetVertexBuffers(0,32,vb,strides,offsets);
    for(unsigned i=0;i<32;i++)if(vb[i]) {t.add("IA VB[%u]=%p stride=%u offset=%u",i,vb[i],strides[i],offsets[i]);resource(t,vb[i]);t.add("\n");vb[i]->Release();}
    ComPtr<ID3D11Buffer> ib;DXGI_FORMAT fmt{};UINT offset=0;c->IAGetIndexBuffer(&ib,&fmt,&offset);
    t.add("IA index=%p format=%u offset=%u",ib.Get(),fmt,offset);resource(t,ib.Get());t.add("\n");
    const char *names[]={"VS","PS","GS","HS","DS"};for(unsigned i=0;i<5;i++)stage(t,names[i],c,i);
    UINT n=16;D3D11_VIEWPORT vp[16]{};c->RSGetViewports(&n,vp);
    for(unsigned i=0;i<n;i++)t.add("viewport[%u]=%g,%g %gx%g depth=%g,%g\n",i,vp[i].TopLeftX,vp[i].TopLeftY,vp[i].Width,vp[i].Height,vp[i].MinDepth,vp[i].MaxDepth);
    n=16;D3D11_RECT rects[16]{};c->RSGetScissorRects(&n,rects);
    for(unsigned i=0;i<n;i++)t.add("scissor[%u]=%ld,%ld,%ld,%ld\n",i,rects[i].left,rects[i].top,rects[i].right,rects[i].bottom);
    ComPtr<ID3D11RasterizerState> rs;c->RSGetState(&rs);t.add("raster=%p",rs.Get());
    if(rs) {D3D11_RASTERIZER_DESC d{};rs->GetDesc(&d);t.add(" fill=%u cull=%u ccw=%d depth-clip=%d scissor=%d msaa=%d aaline=%d depth-bias=%d,%g,%g",d.FillMode,d.CullMode,d.FrontCounterClockwise,d.DepthClipEnable,d.ScissorEnable,d.MultisampleEnable,d.AntialiasedLineEnable,d.DepthBias,d.DepthBiasClamp,d.SlopeScaledDepthBias);}
    else t.add(" default D3D11 raster state");t.add("\n");
    ID3D11RenderTargetView *rt[8]{};ComPtr<ID3D11DepthStencilView> ds;c->OMGetRenderTargets(8,rt,&ds);
    for(unsigned i=0;i<8;i++)if(rt[i]) {D3D11_RENDER_TARGET_VIEW_DESC d{};rt[i]->GetDesc(&d);t.add("RTV[%u]=%p view-format=%u view-dimension=%u",i,rt[i],d.Format,d.ViewDimension);uint32_t range[3]{};std::memcpy(range,&d.Buffer,sizeof(range));t.add(" view-range=%u,%u,%u",range[0],range[1],range[2]);view_resource(t,rt[i]);t.add("\n");rt[i]->Release();}
    if(ds) {D3D11_DEPTH_STENCIL_VIEW_DESC d{};ds->GetDesc(&d);t.add("DSV=%p view-format=%u view-dimension=%u flags=%u",ds.Get(),d.Format,d.ViewDimension,d.Flags);uint32_t range[3]{};std::memcpy(range,&d.Texture2DArray,sizeof(range));t.add(" view-range=%u,%u,%u",range[0],range[1],range[2]);view_resource(t,ds.Get());t.add("\n");}
    ComPtr<ID3D11BlendState> blend;FLOAT factor[4]{};UINT mask=0;c->OMGetBlendState(&blend,factor,&mask);
    t.add("blend=%p factor=%g,%g,%g,%g sample-mask=%08x",blend.Get(),factor[0],factor[1],factor[2],factor[3],mask);
    if(blend) {D3D11_BLEND_DESC d{};blend->GetDesc(&d);t.add(" alpha-to-coverage=%d independent=%d\n",d.AlphaToCoverageEnable,d.IndependentBlendEnable);for(unsigned i=0;i<(d.IndependentBlendEnable?8u:1u);i++){auto &v=d.RenderTarget[i];t.add("blend[%u] enabled=%d color=%u,%u,%u alpha=%u,%u,%u write-mask=%u\n",i,v.BlendEnable,v.SrcBlend,v.DestBlend,v.BlendOp,v.SrcBlendAlpha,v.DestBlendAlpha,v.BlendOpAlpha,v.RenderTargetWriteMask);}if(!d.IndependentBlendEnable)t.add("blend[1..7] use blend[0] (independent blending disabled)\n");}
    else t.add(" default D3D11 blend state\n");
    ComPtr<ID3D11DepthStencilState> depth;UINT ref=0;c->OMGetDepthStencilState(&depth,&ref);t.add("depth=%p stencil-ref=%u",depth.Get(),ref);
    if(depth) {D3D11_DEPTH_STENCIL_DESC d{};depth->GetDesc(&d);t.add(" enabled=%d write=%u func=%u stencil=%d masks=%u,%u front=%u,%u,%u,%u back=%u,%u,%u,%u",d.DepthEnable,d.DepthWriteMask,d.DepthFunc,d.StencilEnable,d.StencilReadMask,d.StencilWriteMask,d.FrontFace.StencilFailOp,d.FrontFace.StencilDepthFailOp,d.FrontFace.StencilPassOp,d.FrontFace.StencilFunc,d.BackFace.StencilFailOp,d.BackFace.StencilDepthFailOp,d.BackFace.StencilPassOp,d.BackFace.StencilFunc);}
    else t.add(" default D3D11 depth state");t.add("\n");
    return t.finish();
}
