#include "native_points.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <exception>
#include <string>
using Microsoft::WRL::ComPtr;
namespace {
struct SavedPoints {
    ID3D11DeviceContext *c;bool touched=false,allowed=true;
    ComPtr<ID3D11GeometryShader> geometry;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11RasterizerState> raster;
    D3D11_PRIMITIVE_TOPOLOGY topology;
    SavedPoints(ID3D11DeviceContext *value):c(value){
        UINT count=0;c->GSGetShader(&geometry,nullptr,&count);allowed=count==0;
        c->GSGetConstantBuffers(13,1,&constants);c->RSGetState(&raster);c->IAGetPrimitiveTopology(&topology);
        ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);allowed&=!hs&&!ds;
        ID3D11Buffer *streams[4]{};c->SOGetTargets(4,streams);
        for(auto *b:streams)if(b){allowed=false;b->Release();}
    }
    ~SavedPoints(){if(touched){c->GSSetShader(geometry.Get(),nullptr,0);auto *cb=constants.Get();
        c->GSSetConstantBuffers(13,1,&cb);c->RSSetState(raster.Get());c->IASetPrimitiveTopology(topology);}}
};
static std::string source(unsigned flags){
    std::string fields="float4 p:SV_Position;float4 d:COLOR0;float4 s:COLOR1;"
        "float4 t0:TEXCOORD0;float4 t1:TEXCOORD1;float4 t2:TEXCOORD2;float4 t3:TEXCOORD3;float f:TEXCOORD4;";
    fields+=(flags&TEMP_POINT_DEPTH4)?"float4 z:TEXCOORD5;":"float3 z:TEXCOORD5;";
    if(flags&TEMP_POINT_EYE_CLIP)fields+="float eye:SV_ClipDistance0;";
    if(flags&TEMP_POINT_SHIFT_FLOAT)fields+="nointerpolation float shift:TEXCOORD7;";
    if(flags&TEMP_POINT_LAYER_UINT)fields+="nointerpolation uint layer:TEXCOORD7;";
    std::string text="cbuffer NativePointConstants:register(b13){float4 pointState;}struct Input{"+fields;
    if(flags&TEMP_POINT_VERTEX_SIZE)text+="float diameter:TEXCOORD8;";
    text+="};struct Output{"+fields+"noperspective float2 pointUV:TEXCOORD8;";
    if(flags&TEMP_POINT_LAYER_UINT)text+="uint arrayLayer:SV_RenderTargetArrayIndex;";
    text+="};[maxvertexcount(4)]void main(point Input v[1],inout TriangleStream<Output> stream){"
        "float4 p=v[0].p;float size=";
    text+=(flags&TEMP_POINT_VERTEX_SIZE)?"v[0].diameter;":"pointState.z;";
    text+="if(!all(isfinite(p))||p.w<=0||!isfinite(size)||size<=0||size>16384)return;";
    if(flags&TEMP_POINT_CENTER_CLIP)text+="if(any(abs(p.xy)>p.w)||p.z<0||p.z>p.w)return;";
    text+="[unroll]for(uint i=0;i<4;++i){Output o;o.p=p;float2 uv=float2(i&1,i>>1);"
        "o.p.xy+=(uv*float2(2,-2)+float2(-1,1))*pointState.xy*size*p.w;"
        "o.d=v[0].d;o.s=v[0].s;o.t0=v[0].t0;o.t1=v[0].t1;o.t2=v[0].t2;o.t3=v[0].t3;"
        "o.f=v[0].f;o.z=v[0].z;o.pointUV=uv;";
    if(flags&TEMP_POINT_EYE_CLIP)text+="o.eye=v[0].eye;";
    if(flags&TEMP_POINT_SHIFT_FLOAT)text+="o.shift=v[0].shift;";
    if(flags&TEMP_POINT_LAYER_UINT)text+="o.layer=v[0].layer;o.arrayLayer=v[0].layer;";
    return text+"stream.Append(o);}stream.RestartStrip();}";
}
}
extern "C" void temp_point_quads_release(TempPointQuadCache *cache){
    if(!cache)return;for(auto *p:cache->shaders)if(p)p->Release();
    if(cache->constants)cache->constants->Release();if(cache->raster)cache->raster->Release();
    if(cache->device)cache->device->Release();std::memset(cache,0,sizeof *cache);
}
static int point_quads_submit(TempPointQuadCache *cache,ID3D11DeviceContext *c,
    const TempPointQuadDesc *input,TempPointQuadSubmit submit,void *opaque){
    if(!cache||!c||!input||!submit||c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return 0;
    const TempPointQuadDesc desc=*input;unsigned flags=desc.layout;
    if(flags>63||(flags&12)==12||!std::isfinite(desc.diameter)||desc.diameter<=0||desc.diameter>16384)return 0;
    if(cache->device&&cache->owner_thread!=GetCurrentThreadId())return 0;
    ComPtr<ID3D11Device> device;c->GetDevice(&device);
    if(cache->device&&cache->device!=device.Get())return 0;
    D3D11_VIEWPORT vp{};UINT count=0;c->RSGetViewports(&count,nullptr);
    if(count!=1)return 0;
    c->RSGetViewports(&count,&vp);
    if(count!=1||!std::isfinite(vp.Width)||!std::isfinite(vp.Height)||vp.Width<=0||vp.Height<=0||vp.Width>16384||vp.Height>16384)return 0;
    SavedPoints saved(c);if(!saved.allowed)return 0;
    D3D11_RASTERIZER_DESC raster{};
    if(saved.raster)saved.raster->GetDesc(&raster);else {raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;}
    raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;
    ComPtr<ID3D11GeometryShader> shader;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11RasterizerState> state;
    if(!cache->shaders[flags]){
        auto text=source(flags);ComPtr<ID3DBlob> blob,error;
        if(FAILED(D3DCompile(text.data(),text.size(),"native_point_quads",nullptr,nullptr,"main","gs_4_0",
            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error))){
            if(error)std::fprintf(stderr,"[NativePoints] shader compile failed: %s\n",static_cast<const char *>(error->GetBufferPointer()));return 0;}
        if(FAILED(device->CreateGeometryShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader)))return 0;
    }
    if(!cache->constants){D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device->CreateBuffer(&b,nullptr,&constants)))return 0;}
    if(!cache->raster_valid||std::memcmp(&raster,&cache->raster_desc,sizeof raster))
        if(FAILED(device->CreateRasterizerState(&raster,&state)))return 0;
    // Commit complete preparation together; rejected inputs never leave partial cache ownership.
    if(!cache->device){cache->device=device.Get();cache->device->AddRef();cache->owner_thread=GetCurrentThreadId();}
    if(shader)cache->shaders[flags]=shader.Detach();if(constants)cache->constants=constants.Detach();
    if(state){if(cache->raster)cache->raster->Release();cache->raster=state.Detach();cache->raster_desc=raster;cache->raster_valid=1;}
    float values[]={1.f/vp.Width,1.f/vp.Height,desc.diameter,0};
    if(!cache->uniform_valid||std::memcmp(values,cache->uploaded,sizeof values)){
        c->UpdateSubresource(cache->constants,0,nullptr,values,0,0);std::memcpy(cache->uploaded,values,sizeof values);
        cache->uniform_valid=1;++cache->uniform_updates;
    }
    saved.touched=true;c->GSSetShader(cache->shaders[flags],nullptr,0);
    c->GSSetConstantBuffers(13,1,&cache->constants);c->RSSetState(cache->raster);
    return submit(opaque);
}

extern "C" int temp_point_quads_submit(TempPointQuadCache *cache,ID3D11DeviceContext *context,
    const TempPointQuadDesc *desc,TempPointQuadSubmit submit,void *opaque){
    try{return point_quads_submit(cache,context,desc,submit,opaque);}
    catch(const std::exception &e){std::fprintf(stderr,"[NativePoints] submission failed: %s\n",e.what());return 0;}
    catch(...){std::fprintf(stderr,"[NativePoints] submission failed: unknown exception\n");return 0;}
}
