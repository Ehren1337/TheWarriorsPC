#ifndef RECOMP_D3D11_IMAGE_H
#define RECOMP_D3D11_IMAGE_H
#include <d3d11.h>
#include "image.h"
static inline int recomp_d3d11_image_desc(const RecompImageDesc *s,D3D11_TEXTURE2D_DESC *out)
{
    if(!out || !recomp_image_valid(s) || s->width>16384 || s->height>16384 || s->layers>2048)return 0;
    static const DXGI_FORMAT formats[]={DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_FORMAT_B8G8R8X8_UNORM,
        DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_BC1_UNORM,DXGI_FORMAT_BC2_UNORM,DXGI_FORMAT_BC3_UNORM,
        DXGI_FORMAT_R16_TYPELESS,DXGI_FORMAT_R24G8_TYPELESS};
    D3D11_TEXTURE2D_DESC d={0};d.Width=s->width;d.Height=s->height;d.MipLevels=s->levels;d.ArraySize=s->layers;
    d.Format=formats[s->format];d.SampleDesc.Count=1;
    d.Usage=s->usage==RECOMP_IMAGE_STAGING?D3D11_USAGE_STAGING:D3D11_USAGE_DEFAULT;
    d.BindFlags=((s->bindings&RECOMP_IMAGE_SAMPLE)?D3D11_BIND_SHADER_RESOURCE:0)|
        ((s->bindings&RECOMP_IMAGE_COLOR)?D3D11_BIND_RENDER_TARGET:0)|
        ((s->bindings&RECOMP_IMAGE_DEPTH)?D3D11_BIND_DEPTH_STENCIL:0)|
        ((s->bindings&RECOMP_IMAGE_STORAGE)?D3D11_BIND_UNORDERED_ACCESS:0);
    d.CPUAccessFlags=((s->cpu_access&RECOMP_IMAGE_READ)?D3D11_CPU_ACCESS_READ:0)|
        ((s->cpu_access&RECOMP_IMAGE_WRITE)?D3D11_CPU_ACCESS_WRITE:0);
    *out=d;return 1;
}
/* Typed depth view of a native typeless image. No source byte-size encoding. */
static inline int recomp_d3d11_depth_image_view(uint32_t format,DXGI_FORMAT *out)
{
    if(!out)return 0;
    if(format==RECOMP_IMAGE_D16_TYPELESS)*out=DXGI_FORMAT_D16_UNORM;
    else if(format==RECOMP_IMAGE_D24S8_TYPELESS)*out=DXGI_FORMAT_D24_UNORM_S8_UINT;
    else return 0;
    return 1;
}
#endif
