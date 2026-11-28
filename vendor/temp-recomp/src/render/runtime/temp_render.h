// Native renderer interop for C runtimes. No guest addresses or Xbox state.
#pragma once
#include <stdint.h>
#include <d3d11.h>
#include "depth_clear.h"
#include "native_points.h"
#include "display_gamma.h"
#include "../../../vendor/xboxrecomp-support/src/render/mesh.h"
#include "../../../vendor/xboxrecomp-support/src/render/view_layers.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TempRender TempRender;
typedef struct TempRenderStats {uint64_t draws,copies,errors,frames;} TempRenderStats;
TempRender *temp_render_attach(ID3D11Device *device,ID3D11DeviceContext *context);
void temp_render_detach(TempRender *render);
int temp_render_draw(TempRender *render,uint32_t count,int indexed);
int temp_render_depth_clear(TempRender *render,ID3D11DepthStencilView *view,const TempDepthClearDesc *desc);
// Explicit native topology/ranges/instances. Serialized immediate submission,
// no waits/copies/ownership transfer. Invalid descriptors alter no native state.
int temp_render_draw_mesh(TempRender *render,const RecompMeshDraw *mesh);
// Explicit native GPU point quads; requires the native_points.h VS/PS contract.
// No console command conversion or image transfer. Restores touched bindings.
int temp_render_draw_point_quads(TempRender *,const RecompMeshDraw *,const TempPointQuadDesc *);
// Array RTV/DSV and routing shaders must already be bound. No resource allocation.
int temp_render_draw_view_layers(TempRender *render,const RecompMeshDraw *mesh,const RecompViewLayers *views);
// One primitive pass; caller-bound GS emits both array slices and viewports.
// Exactly two views, one mesh instance, first_instance zero. No allocations.
int temp_render_draw_geometry_pair(TempRender *render,const RecompMeshDraw *mesh,const RecompViewLayers *views);
int temp_render_copy(TempRender *render,ID3D11Texture2D *dst,uint32_t dstSub,
    uint32_t x,uint32_t y,uint32_t z,ID3D11Texture2D *src,uint32_t srcSub,const D3D11_BOX *box);
// Logical GPU-only ordering on the caller-serialized immediate context.
// Does not flush, wait, publish CPU pixels, signal a completion, or establish
// an unordered-memory barrier. Reject null/deferred/wrong-thread contexts.
int temp_render_queue_order(TempRender *render);
// True completion of prior native GPU work. Serialized owner/immediate context.
// timeout1..5000ms; 1 complete,0 rejection/failure,-1 unavailable before submission.
// Unavailable callers may use their existing GPU query wait; failures never ack.
int temp_render_wait_gpu(TempRender *render,uint32_t timeout_ms);
TempRenderStats temp_render_stats(const TempRender *render);
// Completed borrowed GPU image to a native window. One display backbuffer,
// no CPU image transfer; restores game bindings. Caller serializes context and
// excludes active game occlusion queries. Unsupported inputs/state return 0.
int temp_render_present(TempRender *render,ID3D11ShaderResourceView *source,unsigned width,unsigned height,
    unsigned opaque_alpha,void *window,unsigned smooth);
// CPU-only thread-safe ramp publication; no D3D work on publishing thread.
// Caller retains render lifetime, serializes detach, and supplies stable input.
// Native presentation consumes a copied snapshot; identity preserves old pixels.
int temp_render_set_display_gamma(TempRender *render,const TempDisplayGamma *gamma);
// Call on the same serialized renderer thread after a completed frame.
void temp_render_end_frame(TempRender *render);
// Arm one complete frame; waits for a Tracy connection. Returns 0 if unavailable/busy.
int temp_render_inspect_request(TempRender *render);
typedef struct TempDrawInspection {
    uint64_t frame;
    uint32_t seen,recorded,omitted,bytes,truncated,active,armed,disconnected;
} TempDrawInspection;
TempDrawInspection temp_render_inspect_status(const TempRender *render);
// Read-only description for tooling/tests, independent of a Tracy connection.
// Returns text bytes; truncated output contains an explicit marker when it fits.
uint32_t temp_render_describe_mesh(TempRender *render,const RecompMeshDraw *mesh,
    char *text,uint32_t capacity,uint32_t *truncated);
uint32_t temp_render_describe_draw(TempRender *render,uint32_t count,int indexed,
    char *text,uint32_t capacity,uint32_t *truncated);
// Optional RenderDoc: initialize before native device creation, arm from any thread.
void temp_render_capture_initialize(void);
void temp_render_capture_request(void);
void temp_render_frame(void);
#ifdef __cplusplus
}
#endif
