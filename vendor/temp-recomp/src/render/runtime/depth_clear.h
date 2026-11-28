// Native depth/stencil rectangle clear. Serialized immediate context and cache.
#pragma once
#include <stdint.h>
#include <d3d11.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TempDepthClear {
    ID3D11VertexShader *vertex;
    ID3D11DepthStencilState *states[3];
    ID3D11RasterizerState *raster;
} TempDepthClear;
typedef struct TempDepthClearDesc {
    uint32_t width,height,left,top,right,bottom;
    uint32_t attachments,stencil; // bit0 depth, bit1 stencil
    float depth;
} TempDepthClearDesc;
// Zero-initialize cache; release before its device. No image, vertex or constant
// buffers. D16/D24S8, single-sample DSV-only texture, one exposed array layer.
// Restores touched bindings. Caller excludes active occlusion/pipeline-statistic
// queries. Unsupported inputs/SO/class instances reject before GPU writes.
int temp_depth_clear_submit(TempDepthClear *cache,ID3D11DeviceContext *context,
    ID3D11DepthStencilView *view,const TempDepthClearDesc *desc);
void temp_depth_clear_release(TempDepthClear *cache);
#ifdef __cplusplus
}
#endif
