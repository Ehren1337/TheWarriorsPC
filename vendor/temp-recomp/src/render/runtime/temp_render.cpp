#include "temp_render.h"
#include "../../../vendor/xboxrecomp-support/src/render/d3d11_mesh.h"
#include "plume_d3d11.h"
#include <cstdio>
#include <memory>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include "native_present.h"
#include "display_gamma_state.h"
#include "depth_clear.h"
#include "draw_capture.h"
#include "draw_state.h"
#include "gpu_timing.h"
#include "gpu_completion_wait.h"
#include "renderdoc_capture.h"
#ifdef NATIVE_RECOMP_TRACY
#include "tracy/Tracy.hpp"
#define TEMP_ZONE(name) ZoneScopedN(name)
#else
#define TEMP_ZONE(name) ((void)0)
#endif
namespace {
struct GammaChannel {
    std::mutex mutex;
    TempDisplayGamma current{};
    TempDisplayGammaSink sink=nullptr;
    void *context=nullptr;
    bool valid=false;
};
// Platform workers are process-long. Avoid a CRT destructor racing a late
// settings publisher; the fixed channel owns no heap allocation or GPU object.
alignas(GammaChannel) unsigned char gamma_channel_storage[sizeof(GammaChannel)];
GammaChannel &gammaChannel=*new(gamma_channel_storage) GammaChannel();
}
std::atomic<uint64_t> temp_display_gamma_applied{0};
extern "C" int temp_display_gamma_publish(const TempDisplayGamma *value) {
    if(!temp_display_gamma_valid(value))return 0;
    TempDisplayGamma copy=*value;
    std::lock_guard<std::mutex> lock(gammaChannel.mutex);
    if(gammaChannel.sink&&!gammaChannel.sink(gammaChannel.context,&copy))return 0;
    gammaChannel.current=copy;gammaChannel.valid=true;return 1;
}
extern "C" int temp_display_gamma_connect(TempDisplayGammaSink sink,void *context) {
    if(!sink)return 0;
    std::lock_guard<std::mutex> lock(gammaChannel.mutex);
    if(gammaChannel.sink)return 0;
    if(gammaChannel.valid&&!sink(context,&gammaChannel.current))return 0;
    gammaChannel.sink=sink;gammaChannel.context=context;return 1;
}
extern "C" int temp_display_gamma_disconnect(TempDisplayGammaSink sink,void *context) {
    if(!sink)return 0;
    std::lock_guard<std::mutex> lock(gammaChannel.mutex);
    if(gammaChannel.sink!=sink||gammaChannel.context!=context)return 0;
    gammaChannel.sink=nullptr;gammaChannel.context=nullptr;return 1;
}
extern "C" int temp_display_gamma_reset(void) {
    std::lock_guard<std::mutex> lock(gammaChannel.mutex);
    if(gammaChannel.sink)return 0;
    gammaChannel.valid=false;return 1;
}
extern "C" uint32_t temp_display_gamma_channel_storage_bytes(void) {
    return sizeof(gamma_channel_storage)+sizeof(void *);
}
struct TempRender {
    std::unique_ptr<plume::RenderDevice> device;
    std::unique_ptr<plume::RenderCommandList> commands;
    TempRenderStats stats{},lastFrame{};
    DWORD ownerThread=GetCurrentThreadId();
    ID3D11Device *nativeDevice=nullptr;
    ID3D11DeviceContext *context=nullptr; // Retained by the borrowed Plume device.
    std::unique_ptr<NativePresent> display;
    DisplayGammaState displayGamma;uint64_t displayGammaApplied=0;
    TempDepthClear depthClear{};
    TempPointQuadCache pointQuads{};
    std::unique_ptr<TempGpuCompletionWait> completionWait;
    DrawCapture inspection;
    std::unique_ptr<RenderdocCapture> capture;
    bool inspectKeys=false,keyDown=false;
#ifdef NATIVE_RECOMP_TRACY
    bool plotsConfigured=false;
    GpuTiming gpuTiming;
    bool gpuTimingAllowed=true;
#endif
};
extern "C" TempRender *temp_render_attach(ID3D11Device *device,ID3D11DeviceContext *context) {
    try {
        auto r=std::make_unique<TempRender>();r->context=context;r->nativeDevice=device;r->device=plume::D3D11WrapDevice(device,context);
        r->commands=plume::D3D11CreateImmediateCommandList(r->device.get());r->commands->begin();r->capture=std::make_unique<RenderdocCapture>(device);
        std::fprintf(stderr,"[Plume] D3D11 immediate interop active; existing device/resources retained\n");
        const char *inspect=std::getenv("TEMP_RECOMP_DRAW_INSPECT");
#ifdef NATIVE_RECOMP_TRACY
        r->gpuTimingAllowed=std::getenv("RECOMP_GPU_TIMESTAMPS")==nullptr && std::getenv("TEMP_RECOMP_GPU_TIMING_OFF")==nullptr;
        // Normal play supports capture when connected; metadata remains idle until F8.
        r->inspectKeys=!(inspect && std::strcmp(inspect,"0")==0);
#endif
        if(inspect && (std::strcmp(inspect,"1")==0 || std::strcmp(inspect,"once")==0)) {
#ifdef NATIVE_RECOMP_TRACY
            r->inspectKeys=true;
            if(std::strcmp(inspect,"once")==0)r->inspection.arm();
            std::fprintf(stderr,"[DrawInspect] enabled; connect Tracy and press F8 in the game for one full frame (8192 draws / 4 MiB metadata maximum)\n");
#else
            std::fprintf(stderr,"[DrawInspect] unavailable: rebuild with Tracy enabled\n");
#endif
        }
        return r.release();
    } catch(const std::exception &e) {std::fprintf(stderr,"[Plume] attach failed: %s\n",e.what());return nullptr;}
}
extern "C" int temp_render_queue_order(TempRender *r) {
    // D3D11 immediate draws/copies form one native command stream. Completion
    // remains the consumer's explicit query/Map contract, never inferred here.
    return r && r->context && r->ownerThread==GetCurrentThreadId() &&
        r->context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE;
}
extern "C" int temp_render_wait_gpu(TempRender *r,uint32_t timeout) {
    TEMP_ZONE("Native GPU completion wait");
    if(!temp_render_queue_order(r) || !timeout || timeout>5000)return 0;
    try {
        if(!r->completionWait)r->completionWait=std::make_unique<TempGpuCompletionWait>();
        return r->completionWait->wait(r->nativeDevice,r->context,timeout);
    }catch(const std::bad_alloc &){return -1;}
}
extern "C" void temp_render_detach(TempRender *r) {
    if(!r)return;
    std::fprintf(stderr,"[Plume] draws=%llu copies=%llu errors=%llu\n",
        (unsigned long long)r->stats.draws,(unsigned long long)r->stats.copies,(unsigned long long)r->stats.errors);
#ifdef NATIVE_RECOMP_TRACY
    r->gpuTiming.close(r->context);
#endif
    temp_point_quads_release(&r->pointQuads);
    temp_depth_clear_release(&r->depthClear);
    delete r;
}
static int drawMesh(TempRender *r,const RecompMeshDraw &mesh,bool setTopology) {
    TEMP_ZONE("Native mesh draw (CPU submission)");
    const uint32_t count=mesh.count;const int indexed=mesh.indexed;
    if(!r)return 0;
    try {
        if(setTopology)r->context->IASetPrimitiveTopology(recomp_mesh_d3d11_topology(mesh.topology));
#ifdef NATIVE_RECOMP_TRACY
        if(r->inspection.reserve(TracyIsConnected)) {
            char text[16384];
            uint32_t capacity=std::min<uint32_t>(sizeof(text),r->inspection.capacity()+1);
            auto d=describe_draw(r->context,r->inspection.frame,r->inspection.seen,count,indexed,text,capacity,&mesh);
            ZoneText(text,d.bytes);
            r->inspection.commit(d.bytes,d.truncated!=0);
        }
#endif
#ifdef NATIVE_RECOMP_TRACY
        bool gpuSampled=r->gpuTiming.drawBegin(r->context);
#endif
        if(indexed)r->commands->drawIndexedInstanced(count,mesh.instances,mesh.first,mesh.base_vertex,mesh.first_instance);
        else r->commands->drawInstanced(count,mesh.instances,mesh.first,mesh.first_instance);
#ifdef NATIVE_RECOMP_TRACY
        r->gpuTiming.drawEnd(r->context,gpuSampled);
#endif
        ++r->stats.draws;return 1;
    } catch(const std::exception &e) {++r->stats.errors;std::fprintf(stderr,"[Plume] draw failed: %s\n",e.what());return 0;}
}
struct PointMeshSubmission {TempRender *render;RecompMeshDraw mesh;};
static int submitPointMesh(void *opaque){auto &p=*static_cast<PointMeshSubmission *>(opaque);return drawMesh(p.render,p.mesh,true);}
extern "C" int temp_render_draw_point_quads(TempRender *r,const RecompMeshDraw *mesh,const TempPointQuadDesc *desc){
    TEMP_ZONE("Native point quads (GPU expansion)");
    if(!r||!mesh||!desc||!recomp_mesh_valid(mesh)||mesh->topology!=RECOMP_MESH_POINTS||!temp_render_queue_order(r))return 0;
    PointMeshSubmission submission{r,*mesh};
    try{return temp_point_quads_submit(&r->pointQuads,r->context,desc,submitPointMesh,&submission);}
    catch(const std::exception &e){++r->stats.errors;std::fprintf(stderr,"[Plume] point draw failed: %s\n",e.what());return 0;}
}
extern "C" int temp_render_depth_clear(TempRender *r,ID3D11DepthStencilView *view,const TempDepthClearDesc *desc) {
    TEMP_ZONE("Native depth/stencil rectangle clear");
    if(!temp_render_queue_order(r))return 0;
    int result=temp_depth_clear_submit(&r->depthClear,r->context,view,desc);
    if(result && desc->left!=desc->right && desc->top!=desc->bottom)++r->stats.draws;
    return result;
}
extern "C" int temp_render_draw(TempRender *r,uint32_t count,int indexed) {
    // Retained interop entry consumes caller-bound topology, including no-op draws.
    RecompMeshDraw mesh{RECOMP_MESH_TRIANGLES,uint32_t(indexed!=0),count,0,1,0,0,0};
    return drawMesh(r,mesh,false);
}
extern "C" int temp_render_draw_mesh(TempRender *r,const RecompMeshDraw *mesh) {
    if(!r || !recomp_mesh_valid(mesh))return 0;
    return drawMesh(r,*mesh,true);
}
static int drawViewLayers(TempRender *r,const RecompMeshDraw *mesh,const RecompViewLayers *views) {
    if(!r || !recomp_mesh_valid(mesh) || !recomp_view_layers_valid(views))return 0;
    D3D11_VIEWPORT vp[4]{};D3D11_RECT scissors[4]{};
    for(unsigned i=0;i<views->count;++i) {
        const auto &p=views->views[i];
        if(p.left<D3D11_VIEWPORT_BOUNDS_MIN || p.top<D3D11_VIEWPORT_BOUNDS_MIN ||
           double(p.left)+p.width>D3D11_VIEWPORT_BOUNDS_MAX || double(p.top)+p.height>D3D11_VIEWPORT_BOUNDS_MAX)return 0;
        vp[i]={p.left,p.top,p.width,p.height,p.min_depth,p.max_depth};
        scissors[i]={views->left,views->top,views->right,views->bottom};
    }
    r->context->RSSetViewports(views->count,vp);r->context->RSSetScissorRects(views->count,scissors);
    return drawMesh(r,*mesh,true);
}
extern "C" int temp_render_draw_view_layers(TempRender *r,const RecompMeshDraw *mesh,const RecompViewLayers *views) {
    if(!mesh || !views || mesh->instances!=views->count)return 0;
    return drawViewLayers(r,mesh,views);
}
extern "C" int temp_render_draw_geometry_pair(TempRender *r,const RecompMeshDraw *mesh,const RecompViewLayers *views) {
    if(!mesh || !views || views->count!=2 || mesh->instances!=1 || mesh->first_instance ||
       (mesh->topology!=RECOMP_MESH_TRIANGLES && mesh->topology!=RECOMP_MESH_TRIANGLE_STRIP &&
        mesh->topology!=RECOMP_MESH_LINES_ADJACENCY))return 0;
    return drawViewLayers(r,mesh,views);
}
extern "C" int temp_render_copy(TempRender *r,ID3D11Texture2D *dst,uint32_t ds,
    uint32_t x,uint32_t y,uint32_t z,ID3D11Texture2D *src,uint32_t ss,const D3D11_BOX *box) {
    TEMP_ZONE("Plume surface copy");
    if(!r)return 0;
    try {plume::D3D11CopyNativeTextureRegion(r->commands.get(),dst,ds,x,y,z,src,ss,box);++r->stats.copies;return 1;}
    catch(const std::exception &e) {++r->stats.errors;std::fprintf(stderr,"[Plume] copy failed: %s\n",e.what());return 0;}
}
extern "C" TempRenderStats temp_render_stats(const TempRender *r) {return r?r->stats:TempRenderStats{};}
extern "C" uint32_t temp_render_describe_mesh(TempRender *r,const RecompMeshDraw *mesh,
    char *text,uint32_t capacity,uint32_t *truncated) {
    if(!recomp_mesh_valid(mesh)) {if(capacity && text)text[0]=0;if(truncated)*truncated=1;return 0;}
    auto d=describe_draw(r?r->context:nullptr,r?r->stats.frames:0,r?r->stats.draws:0,
        mesh->count,mesh->indexed,text,capacity,mesh);
    if(truncated)*truncated=d.truncated;
    return d.bytes;
}
extern "C" uint32_t temp_render_describe_draw(TempRender *r,uint32_t count,int indexed,
    char *text,uint32_t capacity,uint32_t *truncated) {
    auto d=describe_draw(r?r->context:nullptr,r?r->stats.frames:0,r?r->stats.draws:0,count,indexed,text,capacity);
    if(truncated)*truncated=d.truncated;
    return d.bytes;
}
extern "C" int temp_render_inspect_request(TempRender *r) {
#ifdef NATIVE_RECOMP_TRACY
    return r && r->inspection.arm()?1:0;
#else
    (void)r;return 0;
#endif
}
extern "C" TempDrawInspection temp_render_inspect_status(const TempRender *r) {
    if(!r)return {};
    const auto &s=r->inspection;
    return {s.frame,s.seen,s.recorded,s.omitted,s.bytes,s.truncated,s.active?1u:0u,s.armed?1u:0u,s.disconnected?1u:0u};
}
extern "C" void temp_render_capture_initialize(void){renderdoc_initialize();}
extern "C" void temp_render_capture_request(void){renderdoc_request();}
extern "C" void temp_render_end_frame(TempRender *r) {
    if(!r)return;
    ++r->stats.frames;
#ifdef NATIVE_RECOMP_TRACY
    // Complete old queries before RenderDoc starts a new capture. A query range
    // must never straddle its capture boundary; timing stays idle during capture.
    r->gpuTiming.finish(r->context,!TracyIsConnected);
#endif
    std::string captureMessage;
    try {captureMessage=r->capture->boundary(r->stats.frames);}
    catch(const std::exception &e){std::fprintf(stderr,"[RenderDoc] capture error: %s\n",e.what());}
#ifdef NATIVE_RECOMP_TRACY
    if(!captureMessage.empty()&&TracyIsConnected)TracyMessage(captureMessage.c_str(),captureMessage.size());
#endif
#ifdef NATIVE_RECOMP_TRACY
    const bool connected=TracyIsConnected;
    if(connected) {
        if(!r->plotsConfigured) {
            TracyPlotConfig("Native draws/frame",tracy::PlotFormatType::Number,true,true,0);
            TracyPlotConfig("Native surface copies/frame",tracy::PlotFormatType::Number,true,true,0);
            r->plotsConfigured=true;
        }
        TracyPlot("Native draws/frame",static_cast<int64_t>(r->stats.draws-r->lastFrame.draws));
        TracyPlot("Native surface copies/frame",static_cast<int64_t>(r->stats.copies-r->lastFrame.copies));
    } else r->plotsConfigured=false;
    r->gpuTiming.boundary(r->nativeDevice,r->context,connected&&r->gpuTimingAllowed&&!r->capture->capturing(),r->stats.frames,[&](const GpuTimingResult &sample){
        TracyPlot("GPU frame span (ms, sampled)",sample.frameMs);
        if(sample.hasDraw)TracyPlot("GPU draw span (ms, sampled)",sample.drawMs);
    });
    if(connected) {
        TracyPlot("GPU timing samples",static_cast<int64_t>(r->gpuTiming.completed));
        TracyPlot("GPU timing dropped",static_cast<int64_t>(r->gpuTiming.busy+r->gpuTiming.disjoint+r->gpuTiming.errors+r->gpuTiming.abandoned));
    }
    // Snapshot the completed capture before boundary() can activate a queued one.
    auto finished=temp_render_inspect_status(r);
    if(r->inspection.boundary(connected,r->stats.frames+1)) {
        char summary[256];int n=std::snprintf(summary,sizeof(summary),
            "[DrawInspect] frame=%llu draws=%u records=%u omitted=%u bytes=%u truncated=%u disconnected=%u",
            static_cast<unsigned long long>(finished.frame),finished.seen,finished.recorded,finished.omitted,
            finished.bytes,finished.truncated,connected?0:1);
        std::fprintf(stderr,"%s\n",summary);
        if(connected)TracyMessage(summary,static_cast<size_t>(n));
    }
    if(r->inspectKeys && connected) {
        DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        bool down=pid==GetCurrentProcessId() && (GetAsyncKeyState(VK_F8)&0x8000)!=0;
        if(down&&!r->keyDown && connected && !r->inspection.active) {
            r->inspection.arm();
            // This boundary is already complete; start now, not a frame later.
            r->inspection.boundary(true,r->stats.frames+1);
        }
        r->keyDown=down;
    } else r->keyDown=false;
#endif
    r->lastFrame=r->stats;
}
extern "C" int temp_render_set_display_gamma(TempRender *r,const TempDisplayGamma *gamma) {
    if(!r||!gamma)return 0;
    try{TempDisplayGamma copied;std::memcpy(&copied,gamma,sizeof copied);return r->displayGamma.publish(copied)?1:0;}
    catch(const std::exception &){return 0;}
}
extern "C" int temp_render_present(TempRender *r,ID3D11ShaderResourceView *source,unsigned width,unsigned height,
    unsigned opaque,void *window,unsigned smooth) {
    if(!r || GetCurrentThreadId()!=r->ownerThread)return 0;
    try {
        if(!r->display)r->display=std::make_unique<NativePresent>(r->device.get(),r->context);
        TempDisplayGamma gamma;uint64_t serial;
        if(r->displayGamma.read_since(r->displayGammaApplied,gamma,serial)){
            if(!r->display->set_gamma(&gamma))return 0;
            r->displayGammaApplied=serial;++temp_display_gamma_applied;
        }
        if(!r->display->draw(source,width,height,opaque,static_cast<HWND>(window),smooth))return 0;
        return r->display->present()?1:0;
    }catch(const std::exception &e){++r->stats.errors;std::fprintf(stderr,"[NativePresent] failed: %s\n",e.what());return -1;}
}
extern "C" void temp_render_frame(void) {
#ifdef NATIVE_RECOMP_TRACY
    FrameMark;
#endif
}
