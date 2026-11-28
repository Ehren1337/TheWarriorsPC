#include "depth_clear.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
using Microsoft::WRL::ComPtr;
namespace {
struct SavedClearState {
    ID3D11DeviceContext *c;bool touched=false,allowed=true;
    ComPtr<ID3D11RenderTargetView> targets[8];ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11BlendState> blend;FLOAT factors[4];UINT sampleMask;
    ComPtr<ID3D11DepthStencilState> z;UINT stencil;
    ComPtr<ID3D11RasterizerState> raster;
    D3D11_VIEWPORT viewports[16];UINT viewportCount=16;
    D3D11_RECT scissors[16];UINT scissorCount=16;
    ComPtr<ID3D11InputLayout> layout;D3D11_PRIMITIVE_TOPOLOGY topology;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue;
    explicit SavedClearState(ID3D11DeviceContext *context):c(context) {
        ID3D11RenderTargetView *raw[8]{};c->OMGetRenderTargets(8,raw,&depth);
        for(unsigned i=0;i<8;++i)targets[i].Attach(raw[i]);
        c->OMGetBlendState(&blend,factors,&sampleMask);c->OMGetDepthStencilState(&z,&stencil);
        c->RSGetState(&raster);c->RSGetViewports(&viewportCount,viewports);c->RSGetScissorRects(&scissorCount,scissors);
        c->IAGetInputLayout(&layout);c->IAGetPrimitiveTopology(&topology);
        UINT n=0;c->VSGetShader(&vs,nullptr,&n);allowed&=n==0;
        n=0;c->PSGetShader(&ps,nullptr,&n);allowed&=n==0;
        n=0;c->GSGetShader(&gs,nullptr,&n);allowed&=n==0;
        n=0;c->HSGetShader(&hs,nullptr,&n);allowed&=n==0;
        n=0;c->DSGetShader(&ds,nullptr,&n);allowed&=n==0;
        c->GetPredication(&predicate,&predicateValue);
        ID3D11Buffer *streams[4]{};c->SOGetTargets(4,streams);
        for(auto *b:streams)if(b){allowed=false;b->Release();}
    }
    ~SavedClearState() {
        if(!touched)return;
        ID3D11RenderTargetView *raw[8]{};for(unsigned i=0;i<8;++i)raw[i]=targets[i].Get();
        c->OMSetRenderTargets(8,raw,depth.Get());c->OMSetBlendState(blend.Get(),factors,sampleMask);
        c->OMSetDepthStencilState(z.Get(),stencil);c->RSSetState(raster.Get());
        c->RSSetViewports(viewportCount,viewports);c->RSSetScissorRects(scissorCount,scissors);
        c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(topology);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->GSSetShader(gs.Get(),nullptr,0);
        c->HSSetShader(hs.Get(),nullptr,0);c->DSSetShader(ds.Get(),nullptr,0);
        c->SetPredication(predicate.Get(),predicateValue);
    }
};
bool prepare(TempDepthClear *cache,ID3D11Device *device,unsigned flags) {
    if(cache->vertex){ComPtr<ID3D11Device> owner;cache->vertex->GetDevice(&owner);if(owner.Get()!=device)return false;}
    else {
        static const char code[]="float4 main(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?3:-1,0,1);}";
        ComPtr<ID3DBlob> blob,error;
        if(FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"main","vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,&error)) ||
           FAILED(device->CreateVertexShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&cache->vertex)))return false;
    }
    if(!cache->raster) {
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;
        r.DepthClipEnable=TRUE;r.ScissorEnable=TRUE;
        if(FAILED(device->CreateRasterizerState(&r,&cache->raster)))return false;
    }
    if(!cache->states[flags-1]) {
        D3D11_DEPTH_STENCIL_DESC z{};z.DepthEnable=(flags&1)!=0;
        z.DepthWriteMask=(flags&1)?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
        z.DepthFunc=D3D11_COMPARISON_ALWAYS;z.StencilEnable=(flags&2)!=0;z.StencilReadMask=z.StencilWriteMask=255;
        z.FrontFace.StencilFunc=D3D11_COMPARISON_ALWAYS;
        z.FrontFace.StencilFailOp=z.FrontFace.StencilDepthFailOp=D3D11_STENCIL_OP_KEEP;
        z.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;z.BackFace=z.FrontFace;
        if(FAILED(device->CreateDepthStencilState(&z,&cache->states[flags-1])))return false;
    }
    return true;
}
}
extern "C" int temp_depth_clear_submit(TempDepthClear *cache,ID3D11DeviceContext *context,
    ID3D11DepthStencilView *view,const TempDepthClearDesc *d) {
    if(!cache || !context || !view || !d || !d->width || !d->height || d->width>4096 || d->height>4096 ||
       d->left>d->right || d->top>d->bottom || d->right>d->width || d->bottom>d->height ||
       !d->attachments || d->attachments>3 || d->stencil>255 || !std::isfinite(d->depth) || d->depth<0 || d->depth>1 ||
       context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return 0;
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};view->GetDesc(&vd);
    if(vd.Flags || (vd.Format!=DXGI_FORMAT_D16_UNORM && vd.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT) ||
       (vd.Format==DXGI_FORMAT_D16_UNORM && (d->attachments&2)) ||
       (vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D &&
        (vd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2DARRAY || vd.Texture2DArray.ArraySize!=1)))return 0;
    ComPtr<ID3D11Resource> resource;view->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;
    if(FAILED(resource.As(&texture)))return 0;
    D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    unsigned mip=vd.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D?vd.Texture2D.MipSlice:vd.Texture2DArray.MipSlice;
    if(td.SampleDesc.Count!=1 || td.BindFlags!=D3D11_BIND_DEPTH_STENCIL || mip>=td.MipLevels ||
       d->width>(td.Width>>mip) || d->height>(td.Height>>mip))return 0;
    ComPtr<ID3D11Device> device,owner;context->GetDevice(&device);view->GetDevice(&owner);
    if(device.Get()!=owner.Get())return 0;
    if(d->left==d->right || d->top==d->bottom)return 1;
    SavedClearState saved(context);if(!saved.allowed || !prepare(cache,device.Get(),d->attachments))return 0;
    saved.touched=true;
    context->SetPredication(nullptr,FALSE);context->OMSetRenderTargets(0,nullptr,view);
    context->OMSetBlendState(nullptr,nullptr,~0u);context->OMSetDepthStencilState(cache->states[d->attachments-1],d->stencil);
    context->IASetInputLayout(nullptr);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(cache->vertex,nullptr,0);context->PSSetShader(nullptr,nullptr,0);context->GSSetShader(nullptr,nullptr,0);
    context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);context->RSSetState(cache->raster);
    D3D11_VIEWPORT vp{0,0,float(d->width),float(d->height),d->depth,d->depth};
    D3D11_RECT rect{LONG(d->left),LONG(d->top),LONG(d->right),LONG(d->bottom)};
    context->RSSetViewports(1,&vp);context->RSSetScissorRects(1,&rect);context->Draw(3,0);return 1;
}
extern "C" void temp_depth_clear_release(TempDepthClear *cache) {
    if(!cache)return;
    if(cache->vertex)cache->vertex->Release();if(cache->raster)cache->raster->Release();
    for(auto *z:cache->states)if(z)z->Release();*cache={};
}
