#include "native_present.h"
#include "plume_d3d11.h"
#include <d3dcompiler.h>
#include <stdexcept>
#include <cstring>
using Microsoft::WRL::ComPtr;
static void checked(HRESULT hr,const char *what){if(FAILED(hr))throw std::runtime_error(what);}
static ComPtr<ID3DBlob> shader(const char *text,const char *profile){
    ComPtr<ID3DBlob> code,error;
    checked(D3DCompile(text,std::strlen(text),nullptr,nullptr,nullptr,"main",profile,
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error),"native presentation shader compilation failed");return code;
}
void NativePresent::initialize(){
    if(initialized)return;
    auto d=plume::D3D11GetDevice(device);
    auto v=shader("struct V{float4 p:SV_Position;float2 uv:TEXCOORD0;};V main(uint i:SV_VertexID){"
        "V o;float2 uv=float2(i==1?2:0,i==2?2:0);o.p=float4(uv.x*2-1,1-uv.y*2,0,1);o.uv=uv;return o;}","vs_4_0");
    auto p=shader("cbuffer C:register(b0){float4 image;float4 allocation;}"
        "cbuffer Gamma:register(b1){uint4 ramp[64];}"
        "Texture2DArray<float4> pixels:register(t0);SamplerState filtering:register(s0);"
        "float channel(uint i,uint shift){return float((ramp[i>>2][i&3]>>shift)&255)/255.0;}"
        "float4 main(float4 position:SV_Position,float2 uv:TEXCOORD0):SV_Target{"
        "float2 q=clamp(uv*image.xy,float2(.5,.5),image.xy-.5)/allocation.xy;"
        "float4 c=pixels.SampleLevel(filtering,float3(q,0),0);"
        "if(image.w!=0){uint3 i=(uint3)round(saturate(c.rgb)*255.0);"
        "c.rgb=float3(channel(i.r,0),channel(i.g,8),channel(i.b,16));}"
        "return float4(c.rgb,image.z!=0?1:c.a);}","ps_4_0");
    checked(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"native presentation VS failed");
    checked(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"native presentation PS failed");
    D3D11_BUFFER_DESC cb{};cb.ByteWidth=32;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    checked(d->CreateBuffer(&cb,nullptr,&constants),"native presentation constants failed");
    // Bind a correctly sized buffer even when identity bypasses its reads; the
    // debug layer validates all shader-declared bindings independent of branch.
    if(!gammaConstants){cb.ByteWidth=sizeof(TempDisplayGamma);
        checked(d->CreateBuffer(&cb,nullptr,&gammaConstants),"native gamma constants failed");}
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    checked(d->CreateSamplerState(&sd,&point),"native point sampler failed");sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    checked(d->CreateSamplerState(&sd,&linear),"native linear sampler failed");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    checked(d->CreateRasterizerState(&rd,&raster),"native presentation raster failed");
    queue=device->createCommandQueue(plume::RenderCommandListType::DIRECT);initialized=true;
}
// Restore exactly the bindings touched by fullscreen presentation. References
// die after restoration; caller must not have an active game occlusion query.
struct SavedDisplayState {
    ID3D11DeviceContext *c;
    ComPtr<ID3D11RenderTargetView> targets[8];ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11BlendState> blend;FLOAT blendFactor[4];UINT sampleMask;
    ComPtr<ID3D11DepthStencilState> z;UINT stencil;
    ComPtr<ID3D11RasterizerState> raster;
    D3D11_VIEWPORT viewports[16];UINT viewportCount=16;
    ComPtr<ID3D11InputLayout> layout;D3D11_PRIMITIVE_TOPOLOGY topology;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11GeometryShader> gs;
    ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
    ComPtr<ID3D11Buffer> constant,gammaConstant;
    ComPtr<ID3D11ShaderResourceView> image;ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue;
    explicit SavedDisplayState(ID3D11DeviceContext *context):c(context){
        ID3D11RenderTargetView *raw[8]{};c->OMGetRenderTargets(8,raw,&depth);
        for(unsigned i=0;i<8;++i)targets[i].Attach(raw[i]);
        c->OMGetBlendState(&blend,blendFactor,&sampleMask);c->OMGetDepthStencilState(&z,&stencil);
        c->RSGetState(&raster);c->RSGetViewports(&viewportCount,viewports);
        c->IAGetInputLayout(&layout);c->IAGetPrimitiveTopology(&topology);
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);
        c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        c->PSGetConstantBuffers(0,1,&constant);c->PSGetConstantBuffers(1,1,&gammaConstant);c->PSGetShaderResources(0,1,&image);c->PSGetSamplers(0,1,&sampler);
        c->GetPredication(&predicate,&predicateValue);
    }
    ~SavedDisplayState(){
        ID3D11ShaderResourceView *none=nullptr;c->PSSetShaderResources(0,1,&none);
        ID3D11RenderTargetView *raw[8]{};for(unsigned i=0;i<8;++i)raw[i]=targets[i].Get();
        c->OMSetRenderTargets(8,raw,depth.Get());c->OMSetBlendState(blend.Get(),blendFactor,sampleMask);c->OMSetDepthStencilState(z.Get(),stencil);
        c->RSSetState(raster.Get());c->RSSetViewports(viewportCount,viewports);
        c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(topology);
        c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(ps.Get(),nullptr,0);c->GSSetShader(gs.Get(),nullptr,0);
        c->HSSetShader(hs.Get(),nullptr,0);c->DSSetShader(ds.Get(),nullptr,0);
        ID3D11Buffer *cb=constant.Get();c->PSSetConstantBuffers(0,1,&cb);
        cb=gammaConstant.Get();c->PSSetConstantBuffers(1,1,&cb);
        ID3D11ShaderResourceView *srv=image.Get();c->PSSetShaderResources(0,1,&srv);
        ID3D11SamplerState *sm=sampler.Get();c->PSSetSamplers(0,1,&sm);c->SetPredication(predicate.Get(),predicateValue);
    }
};
bool NativePresent::set_gamma(const TempDisplayGamma *gamma) {
    if(!temp_display_gamma_valid(gamma))return false;
    bool active=!temp_display_gamma_identity(gamma);
    if(active){
        if(!gammaConstants){D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(TempDisplayGamma);
            desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA data{};data.pSysMem=gamma;
            checked(plume::D3D11GetDevice(device)->CreateBuffer(&desc,&data,&gammaConstants),"native gamma constants failed");
        }else context->UpdateSubresource(gammaConstants.Get(),0,nullptr,gamma,0,0);
    }
    gammaActive=active;return true;
}
bool NativePresent::draw(ID3D11ShaderResourceView *source,unsigned w,unsigned h,unsigned opaque,HWND target,unsigned smooth){
    prepared=false;
    if(!source||!w||!h||w>4096||h>4096||opaque>1||smooth>1||!target||!IsWindow(target))return false;
    RECT client{};if(!GetClientRect(target,&client)||client.right<=0||client.bottom<=0)return false;
    if(uint64_t(client.right)*client.bottom*4>64*1024*1024)return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};source->GetDesc(&sv);
    if(sv.Format!=DXGI_FORMAT_B8G8R8A8_UNORM||sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY||
        sv.Texture2DArray.ArraySize!=1||sv.Texture2DArray.MostDetailedMip||sv.Texture2DArray.MipLevels!=1)return false;
    ComPtr<ID3D11Resource> resource;source->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;
    if(FAILED(resource.As(&texture)))return false;D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    ComPtr<ID3D11Device> owner;source->GetDevice(&owner);
    if(owner.Get()!=plume::D3D11GetDevice(device)||td.Width<w||td.Height<h||td.SampleDesc.Count!=1||
        sv.Texture2DArray.FirstArraySlice>=td.ArraySize)return false;
    // Drawing must not alter game stream-output/UAV contents or lose dynamic
    // shader class instances. Reject these unsupported interop states explicitly.
    ID3D11Buffer *so[4]{};context->SOGetTargets(4,so);bool unsupported=false;
    for(auto *b:so)if(b){unsupported=true;b->Release();}
    ID3D11UnorderedAccessView *uav[8]{};context->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,8,uav);
    for(auto *u:uav)if(u){unsupported=true;u->Release();}
    UINT count=0;{ComPtr<ID3D11VertexShader> current;context->VSGetShader(&current,nullptr,&count);}unsupported|=count!=0;
    count=0;{ComPtr<ID3D11PixelShader> current;context->PSGetShader(&current,nullptr,&count);}unsupported|=count!=0;
    count=0;{ComPtr<ID3D11GeometryShader> current;context->GSGetShader(&current,nullptr,&count);}unsupported|=count!=0;
    count=0;{ComPtr<ID3D11HullShader> current;context->HSGetShader(&current,nullptr,&count);}unsupported|=count!=0;
    count=0;{ComPtr<ID3D11DomainShader> current;context->DSGetShader(&current,nullptr,&count);}unsupported|=count!=0;
    ID3D11UnorderedAccessView *compute[8]{};context->CSGetUnorderedAccessViews(0,8,compute);
    for(auto *u:compute)if(u){ComPtr<ID3D11Resource> bound;u->GetResource(&bound);
        unsupported|=bound.Get()==resource.Get();u->Release();}
    if(unsupported)return false;
    initialize();
    // Swapchain creation/resizing can unbind OM state, so save before either.
    {SavedDisplayState saved(context);
        if(!swap||window!=target){output.Reset();swap.reset();plume::RenderSwapChainDesc desc{};
            desc.renderWindow=target;desc.format=plume::RenderFormat::B8G8R8A8_UNORM;desc.textureCount=1;
            swap=queue->createSwapChain(desc);swap->setVsyncEnabled(false);window=target;
        }
        if(swap->needsResize()){output.Reset();swap->resize();}
        auto back=plume::D3D11GetTexture2D(swap->getTexture(0));
        if(!output)checked(plume::D3D11GetDevice(device)->CreateRenderTargetView(back,nullptr,&output),"native display target failed");
        backbufferBytes=uint64_t(swap->getWidth())*swap->getHeight()*4;
        context->SetPredication(nullptr,FALSE);context->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView *none=nullptr;context->PSSetShaderResources(0,1,&none);
        FLOAT black[4]={0,0,0,1};context->ClearRenderTargetView(output.Get(),black);
        unsigned dw=swap->getWidth(),dh=swap->getHeight();
        if(uint64_t(dw)*h>uint64_t(dh)*w)dw=unsigned(uint64_t(dh)*w/h);else dh=unsigned(uint64_t(dw)*h/w);
        if(!dw||!dh)return false;
        D3D11_VIEWPORT vp{float((swap->getWidth()-dw)/2),float((swap->getHeight()-dh)/2),float(dw),float(dh),0,1};
        context->RSSetState(raster.Get());context->RSSetViewports(1,&vp);
        ID3D11RenderTargetView *rt=output.Get();context->OMSetRenderTargets(1,&rt,nullptr);
        context->OMSetBlendState(nullptr,nullptr,~0u);context->OMSetDepthStencilState(nullptr,0);
        context->IASetInputLayout(nullptr);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);context->GSSetShader(nullptr,nullptr,0);
        context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);
        const float cb[8]={float(w),float(h),float(opaque),gammaActive?1.0f:0.0f,float(td.Width),float(td.Height),0,0};
        context->UpdateSubresource(constants.Get(),0,nullptr,cb,0,0);ID3D11Buffer *buffer=constants.Get();context->PSSetConstantBuffers(0,1,&buffer);
        buffer=gammaConstants.Get();context->PSSetConstantBuffers(1,1,&buffer);
        ID3D11SamplerState *sampler=smooth?linear.Get():point.Get();context->PSSetSamplers(0,1,&sampler);context->PSSetShaderResources(0,1,&source);
        context->Draw(3,0);
    }
    prepared=true;return true;
}
bool NativePresent::present(){
    if(!swap||!prepared)return false;prepared=false;
    if(!swap->present(0,nullptr,0))++occluded;
    ++frames;return true;
}
ID3D11Texture2D *NativePresent::backbuffer()const{return swap?plume::D3D11GetTexture2D(swap->getTexture(0)):nullptr;}
