// Native GPU point-to-quad expansion. No console state or guest addresses.
#pragma once
#include <stdint.h>
#include <d3d11.h>
#ifdef __cplusplus
extern "C" {
#endif
enum TempPointLayout {
    TEMP_POINT_DEPTH4=1, TEMP_POINT_EYE_CLIP=2,
    TEMP_POINT_SHIFT_FLOAT=4, TEMP_POINT_LAYER_UINT=8,
    TEMP_POINT_VERTEX_SIZE=16, TEMP_POINT_CENTER_CLIP=32
};
typedef struct TempPointQuadDesc {float diameter;uint32_t layout;} TempPointQuadDesc;
// VS->GS: SV_Position, COLOR0/1 float4, TEXCOORD0..3 float4,
// TEXCOORD4 float fog, TEXCOORD5 float3 (DEPTH4: float4).
// Optional SV_ClipDistance0 float, TEXCOORD7 float shift OR uint array layer,
// TEXCOORD8 float per-vertex diameter. GS preserves fields and emits float2
// point coordinates on TEXCOORD8. Caller owns VS/PS, input buffers and targets;
// a material may use point coordinates for sprite/coverage shading.
// Quads use the bound viewport; CENTER_CLIP additionally clips the center.
// Invalid/nonpositive/nonfinite per-vertex diameters or W emit no quad.
typedef struct TempPointQuadCache {
    ID3D11Device *device;
    ID3D11GeometryShader *shaders[64];
    ID3D11Buffer *constants;
    ID3D11RasterizerState *raster;
    D3D11_RASTERIZER_DESC raster_desc;
    float uploaded[4];
    uint32_t owner_thread,uniform_updates;
    int raster_valid,uniform_valid;
} TempPointQuadCache;
#ifdef __cplusplus
} // The C++ callback may throw; the public C boundary converts failure to zero.
#endif
typedef int (*TempPointQuadSubmit)(void *context);
#ifdef __cplusplus
extern "C" {
#endif
// Zero-init cache, never copy, release before device/context teardown. Serialized
// immediate owner context only. No image/vertex buffers or CPU transfers.
// One16B constant buffer, lazy bounded GS cache, one normalized raster state.
// Restores GS/CB13/raster/topology. Active SO/tessellation/GS class instances
// reject before submission; caller excludes pipeline/occlusion queries.
int temp_point_quads_submit(TempPointQuadCache *,ID3D11DeviceContext *,
    const TempPointQuadDesc *,TempPointQuadSubmit,void *context);
void temp_point_quads_release(TempPointQuadCache *);
#ifdef __cplusplus
}
#endif
