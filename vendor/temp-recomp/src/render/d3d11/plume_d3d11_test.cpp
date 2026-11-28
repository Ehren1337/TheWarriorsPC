// Bounded, real-device tests; no screenshots or game assets.
#include "plume_d3d11.h"
#include "temp_render.h"
#include "../runtime/draw_capture.h"
#include "../runtime/gpu_timing.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <iostream>
#include <cstring>
#include <stdexcept>
#include <thread>
using namespace plume;
using Microsoft::WRL::ComPtr;
static unsigned checks=0;
static void check(bool ok,const char *message){if(!ok)throw std::runtime_error(message);++checks;}
static void hr(HRESULT result){check(SUCCEEDED(result),"D3D11 operation failed");}
template<class F> static void rejected(F f){bool fail=false;try{f();}catch(const std::invalid_argument &){fail=true;}check(fail,"unsupported/invalid operation was silently accepted");}
static std::unique_ptr<RenderShader> shader(RenderDevice *d,const char *source,const char *target){ComPtr<ID3DBlob> code,error;HRESULT result=D3DCompile(source,std::strlen(source),nullptr,nullptr,nullptr,"main",target,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);if(FAILED(result)){if(error)std::cerr<<static_cast<const char *>(error->GetBufferPointer());hr(result);}return d->createShader(code->GetBufferPointer(),code->GetBufferSize(),"main",RenderShaderFormat::DXBC);}
static std::unique_ptr<RenderTexture> readback(RenderDevice *device,const RenderTexture *source){auto native=D3D11GetTexture2D(source);D3D11_TEXTURE2D_DESC desc{};native->GetDesc(&desc);desc.BindFlags=0;desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> texture;hr(D3D11GetDevice(device)->CreateTexture2D(&desc,nullptr,&texture));return D3D11WrapTexture2D(device,texture.Get(),RenderFormat::R8G8B8A8_UNORM);}
static void run(bool warp){
    auto api=D3D11CreateRenderInterface(warp,true);
    check(api->getCapabilities().shaderFormat==RenderShaderFormat::DXBC,"wrong shader format");
    auto device=api->createDevice();auto borrowed=D3D11WrapDevice(D3D11GetDevice(device.get()),D3D11GetContext(device.get()));
    check(D3D11GetDevice(device.get())==D3D11GetDevice(borrowed.get()),"borrowed device differs");
    auto native=D3D11GetDevice(device.get());auto context=D3D11GetContext(device.get());
    ComPtr<ID3D11InfoQueue> info;hr(native->QueryInterface(IID_PPV_ARGS(&info)));info->ClearStoredMessages();
    auto queue=borrowed->createCommandQueue(RenderCommandListType::DIRECT);auto cmd=queue->createCommandList();auto fence=borrowed->createCommandFence();
    auto src=borrowed->createBuffer(RenderBufferDesc::UploadBuffer(256));auto dst=borrowed->createBuffer(RenderBufferDesc::ReadbackBuffer(256));
    auto ptr=static_cast<unsigned char *>(src->map());for(unsigned i=0;i<256;i++)ptr[i]=static_cast<unsigned char>(i^0x5a);src->unmap();
    auto imported=D3D11WrapBuffer(borrowed.get(),D3D11GetBuffer(src.get()));check(D3D11GetBuffer(imported.get())==D3D11GetBuffer(src.get()),"buffer import allocated a copy");
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    cmd->begin();cmd->copyBuffer(dst.get(),imported.get());cmd->end();queue->executeCommandLists(cmd.get(),fence.get());queue->waitForCommandFence(fence.get());
    D3D11_PRIMITIVE_TOPOLOGY topology{};context->IAGetPrimitiveTopology(&topology);check(topology==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP,"borrowed submission lost caller state");
    ptr=static_cast<unsigned char *>(dst->map());for(unsigned i=0;i<256;i++)check(ptr[i]==static_cast<unsigned char>(i^0x5a),"buffer copy mismatch");dst->unmap();
    auto color=borrowed->createTexture(RenderTextureDesc::ColorTarget(8,8,RenderFormat::R8G8B8A8_UNORM));auto colorImport=D3D11WrapTexture2D(borrowed.get(),D3D11GetTexture2D(color.get()),RenderFormat::R8G8B8A8_UNORM);
    check(D3D11GetTexture2D(colorImport.get())==D3D11GetTexture2D(color.get()),"texture import allocated a copy");
    const RenderTexture *attachment=colorImport.get();auto fb=borrowed->createFramebuffer(RenderFramebufferDesc(&attachment,1));auto staging=readback(borrowed.get(),color.get());
    auto vs=shader(borrowed.get(),"float4 main(uint i:SV_VertexID):SV_Position { return float4(i==1?3:-1,i==2?3:-1,0,1); }","vs_5_0");
    auto ps=shader(borrowed.get(),"cbuffer C:register(b0){float4 c;}; float4 main():SV_Target{return c;}","ps_5_0");
    RenderPushConstantRange push(0,0,0,16,RenderShaderStageFlag::PIXEL);RenderPipelineLayoutDesc ld(&push,1,nullptr,0);auto layout=borrowed->createPipelineLayout(ld);
    RenderGraphicsPipelineDesc pd;pd.pipelineLayout=layout.get();pd.vertexShader=vs.get();pd.pixelShader=ps.get();pd.renderTargetCount=1;pd.renderTargetFormat[0]=RenderFormat::R8G8B8A8_UNORM;pd.renderTargetBlend[0]=RenderBlendDesc::Copy();auto pipeline=borrowed->createGraphicsPipeline(pd);
    RenderColor green(0,1,0,1);cmd->begin();cmd->setFramebuffer(fb.get());cmd->clearColor(0,RenderColor(0,0,0,1));cmd->setPipeline(pipeline.get());cmd->setGraphicsPipelineLayout(layout.get());cmd->setViewports(RenderViewport(0,0,8,8));cmd->setScissors(RenderRect(2,2,6,6));cmd->setGraphicsPushConstants(0,green.rgba);cmd->drawInstanced(3,1,0,0);cmd->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(color.get(),RenderTextureLayout::COPY_SOURCE));cmd->copyTexture(staging.get(),color.get());cmd->end();queue->executeCommandLists(cmd.get(),fence.get());queue->waitForCommandFence(fence.get());
    D3D11_MAPPED_SUBRESOURCE mapped{};hr(context->Map(D3D11GetTexture2D(staging.get()),0,D3D11_MAP_READ,0,&mapped));
    for(unsigned y=0;y<8;y++)for(unsigned x=0;x<8;x++){auto p=static_cast<unsigned char *>(mapped.pData)+y*mapped.RowPitch+x*4;bool inside=x>=2&&x<6&&y>=2&&y<6;check(p[0]==0 && p[1]==(inside?255:0) && p[2]==0 && p[3]==255,"scissored draw pixels mismatch");}context->Unmap(D3D11GetTexture2D(staging.get()),0);
    // Import an already-bound native graphics pipeline without resetting it.
    auto immediate=D3D11CreateImmediateCommandList(borrowed.get());immediate->begin();
    immediate->setFramebuffer(fb.get());immediate->setPipeline(pipeline.get());
    immediate->setGraphicsPipelineLayout(layout.get());immediate->setViewports(RenderViewport(0,0,8,8));
    immediate->setScissors(RenderRect(0,0,8,8));immediate->setGraphicsPushConstants(0,green.rgba);
    auto runtime=temp_render_attach(native,context);check(runtime!=nullptr,"runtime attach failed");
    check(!temp_render_queue_order(nullptr),"null queue order accepted");
    D3D11_PRIMITIVE_TOPOLOGY orderTopology{};context->IAGetPrimitiveTopology(&orderTopology);
    check(temp_render_queue_order(runtime),"native queue ordering rejected");
    int foreignOrder=1;std::thread foreign([&]{foreignOrder=temp_render_queue_order(runtime);});foreign.join();
    check(!foreignOrder,"foreign thread ordered immediate context");
    context->IAGetPrimitiveTopology(&topology);check(topology==orderTopology,"queue ordering changed native bindings");
    // Inspect a real state, including high API slots; getters must not alter it
    // or retain any extra COM references. No texture readback in the inspector.
    ComPtr<ID3D11Buffer> indices;
    D3D11_BUFFER_DESC ibd{};ibd.ByteWidth=16;ibd.BindFlags=D3D11_BIND_INDEX_BUFFER|D3D11_BIND_VERTEX_BUFFER;
    const uint32_t indexData[4]={0,1,2,0};D3D11_SUBRESOURCE_DATA initial{indexData,0,0};
    hr(native->CreateBuffer(&ibd,&initial,&indices));
    context->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R32_UINT,4);
    ID3D11Buffer *vb31=indices.Get();UINT stride31=4,offset31=0;context->IASetVertexBuffers(31,1,&vb31,&stride31,&offset31);
    ComPtr<ID3D11Texture2D> inspectTex;D3D11_TEXTURE2D_DESC td{};td.Width=4;td.Height=8;td.MipLevels=1;td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    hr(native->CreateTexture2D(&td,nullptr,&inspectTex));ComPtr<ID3D11ShaderResourceView> inspectSrv;
    hr(native->CreateShaderResourceView(inspectTex.Get(),nullptr,&inspectSrv));
    ID3D11ShaderResourceView *srv127=inspectSrv.Get();context->PSSetShaderResources(127,1,&srv127);
    auto refCount=inspectSrv->AddRef();inspectSrv->Release();
    char text[16384];uint32_t truncated=0;
    for(unsigned repeat=0;repeat<64;repeat++) {
        auto length=temp_render_describe_draw(runtime,7,1,text,sizeof(text),&truncated);
        check(length==std::strlen(text)&&!truncated,"state description length/truncation wrong");
        check(std::strstr(text,"call=DrawIndexedInstanced count=7 instances=1")!=nullptr,"indexed draw arguments missing");
        check(std::strstr(text,"IA VB[31]=") && std::strstr(text,"PS SRV[127]=") && std::strstr(text,"size=4x8") &&
              std::strstr(text,"viewport[0]=0,0 8x8") && std::strstr(text,"scissor[0]=0,0,8,8") && std::strstr(text,"RTV[0]="),"bound state missing");
    }
    auto afterRef=inspectSrv->AddRef();inspectSrv->Release();check(afterRef==refCount,"inspection leaked COM references");
    struct {char text[64];uint32_t guard;} guarded{};guarded.guard=0xabcdef12;
    auto shortLength=temp_render_describe_draw(runtime,3,0,guarded.text,sizeof(guarded.text),&truncated);
    check(truncated&&shortLength==63&&guarded.text[63]==0&&guarded.guard==0xabcdef12&&std::strstr(guarded.text,"[metadata truncated]"),"bounded description overflow/unmarked truncation");
    check(temp_render_describe_draw(nullptr,3,0,nullptr,0,&truncated)==0&&truncated,"invalid description accepted");
    ComPtr<ID3D11ShaderResourceView> stillSrv;context->PSGetShaderResources(127,1,&stillSrv);
    check(stillSrv.Get()==inspectSrv.Get(),"inspection changed resource binding");stillSrv.Reset();
    D3D11_PRIMITIVE_TOPOLOGY inspectedTopology{};context->IAGetPrimitiveTopology(&inspectedTopology);
    check(inspectedTopology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,"inspection changed topology");
    srv127=nullptr;context->PSSetShaderResources(127,1,&srv127);
    vb31=nullptr;context->IASetVertexBuffers(31,1,&vb31,&stride31,&offset31);
    context->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
    check(temp_render_draw(runtime,3,0)==1,"immediate runtime draw failed");
    temp_render_end_frame(runtime);check(temp_render_stats(runtime).frames==1,"runtime frame count not updated");
    // Partial first frames, held keys/repeated arms, budget overflow and reconnect.
    DrawCapture capture;check(capture.arm()&&!capture.arm(),"capture arm not idempotent");
    check(!capture.boundary(false,1)&&capture.armed&&!capture.active,"disconnected capture started");
    check(!capture.boundary(true,2)&&capture.active&&capture.frame==2,"full frame boundary did not start capture");
    check(capture.reserve(true),"first draw omitted");capture.commit(DrawCapture::MaxBytes-1,false);
    check(capture.reserve(true)&&capture.capacity()==1,"last byte budget unavailable");capture.commit(1,true);
    check(!capture.reserve(true)&&capture.seen==3&&capture.recorded==2&&capture.omitted==1&&capture.truncated==1,"capture byte budget failed");
    check(capture.boundary(true,3)&&!capture.active&&!capture.armed,"capture did not stop after one frame");
    check(capture.arm()&&!capture.boundary(true,4),"capture could not rearm");
    for(unsigned i=0;i<DrawCapture::MaxDraws;i++){check(capture.reserve(true),"draw budget prematurely exhausted");capture.commit(1,false);}
    check(!capture.reserve(true)&&capture.omitted==1,"draw limit not enforced");
    check(!capture.reserve(false)&&capture.omitted==2,"disconnect omitted count wrong");
    check(capture.boundary(false,5)&&capture.disconnected&&!capture.active,"disconnect capture not marked");
    immediate->setFramebuffer(nullptr);
    check(temp_render_copy(runtime,D3D11GetTexture2D(staging.get()),0,0,0,0,D3D11GetTexture2D(color.get()),0,nullptr)==1,"runtime copy failed");
    hr(context->Map(D3D11GetTexture2D(staging.get()),0,D3D11_MAP_READ,0,&mapped));
    for(unsigned y=0;y<8;y++)for(unsigned x=0;x<8;x++){
        auto p=static_cast<unsigned char *>(mapped.pData)+y*mapped.RowPitch+x*4;
        check(p[0]==0 && p[1]==255 && p[2]==0 && p[3]==255,"runtime lost existing pipeline bindings");
    }
    context->Unmap(D3D11GetTexture2D(staging.get()),0);
    auto stats=temp_render_stats(runtime);check(stats.draws==1 && stats.copies==1 && !stats.errors,"runtime counters wrong");
    immediate->end();rejected([&]{queue->executeCommandLists(immediate.get());});
    temp_render_detach(runtime);
    ComPtr<ID3D11RenderTargetView> timingTarget;hr(native->CreateRenderTargetView(D3D11GetTexture2D(color.get()),nullptr,&timingTarget));ID3D11RenderTargetView *timingRtv=timingTarget.Get();context->OMSetRenderTargets(1,&timingRtv,nullptr);
    GpuTiming timing;unsigned gpuResults=0,drawResults=0;
    auto sample=[&](const GpuTimingResult &v){check(v.frame%8==0 && std::isfinite(v.frameMs) && v.frameMs>=0,"GPU frame timestamp invalid");if(v.hasDraw){check(std::isfinite(v.drawMs)&&v.drawMs>=0&&v.drawMs<=v.frameMs,"GPU draw timestamp invalid");++drawResults;}++gpuResults;};
    timing.boundary(native,context,true,0,sample);
    bool timed=timing.drawBegin(context);check(timed,"first sample draw missing");context->Draw(3,0);timing.drawEnd(context,timed);
    timing.boundary(native,context,true,1,sample);
    context->Flush(); // Explicit test-only GPU progress, never used by runtime queries.
    for(unsigned i=0;i<200 && !gpuResults;i++){timing.boundary(native,context,true,1,sample);Sleep(1);}
    check(gpuResults==1&&drawResults==1&&timing.queryObjects==5,"GPU timing did not return valid bounded sample");
    timing.boundary(native,context,true,8,sample);timing.boundary(native,context,false,9,sample);context->Flush();
    for(unsigned i=0;i<200&&!timing.abandoned;i++){timing.boundary(native,context,true,9,sample);Sleep(1);}
    check(timing.abandoned==1&&gpuResults==1,"GPU sample leaked across disconnect");
    check(timing.queryObjects<=20&&!timing.errors&&!timing.disjoint,"GPU query pool/error bound failed");timing.close(context);check(!timing.queryObjects,"GPU timing objects retained after shutdown");
    auto storage=borrowed->createBuffer(RenderBufferDesc::DefaultBuffer(64,RenderBufferFlag::STORAGE|RenderBufferFlag::UNORDERED_ACCESS));auto computeRead=borrowed->createBuffer(RenderBufferDesc::ReadbackBuffer(64));
    RenderDescriptorRange rw(RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER,0,1);RenderDescriptorSetDesc ds(&rw,1);RenderPipelineLayoutDesc cld(nullptr,0,&ds,1);auto cl=borrowed->createPipelineLayout(cld);auto set=borrowed->createDescriptorSet(ds);set->setBuffer(0,storage.get());
    auto cs=shader(borrowed.get(),"RWByteAddressBuffer b:register(u0);[numthreads(16,1,1)]void main(uint3 i:SV_DispatchThreadID){b.Store(i.x*4,i.x*7+3);}","cs_5_0");RenderComputePipelineDesc cd(cl.get(),cs.get(),16,1,1);auto compute=borrowed->createComputePipeline(cd);
    cmd->begin();cmd->setPipeline(compute.get());cmd->setComputePipelineLayout(cl.get());cmd->setComputeDescriptorSet(set.get(),0);cmd->dispatch(1,1,1);cmd->barriers(RenderBarrierStage::COPY,RenderBufferBarrier(storage.get(),RenderBufferAccess::READ));cmd->copyBuffer(computeRead.get(),storage.get());cmd->end();queue->executeCommandLists(cmd.get(),fence.get());queue->waitForCommandFence(fence.get());
    auto words=static_cast<uint32_t *>(computeRead->map());for(unsigned i=0;i<16;i++)check(words[i]==i*7+3,"compute dispatch mismatch");computeRead->unmap();
    check(!borrowed->getCapabilities().raytracing && !borrowed->getCapabilities().descriptorIndexing && !borrowed->getCapabilities().bufferDeviceAddress,"unsupported capabilities advertised");
    rejected([&]{borrowed->createBuffer(RenderBufferDesc::UploadBuffer(UINT64_MAX));});rejected([&]{src->getDeviceAddress();});rejected([&]{borrowed->createQueryPool(2);});rejected([&]{borrowed->createShader("SPV!",4,"main",RenderShaderFormat::SPIRV);});
    auto semaphore=borrowed->createCommandSemaphore();RenderCommandSemaphore *wait=semaphore.get();rejected([&]{queue->executeCommandLists(nullptr,0,&wait,1);});
    queue->executeCommandLists(nullptr,0,nullptr,0,&wait,1);queue->executeCommandLists(nullptr,0,&wait,1);rejected([&]{queue->executeCommandLists(nullptr,0,&wait,1);});
    cmd->begin();rejected([&]{cmd->copyBufferRegion(dst->at(250),src->at(0),8);});rejected([&]{cmd->clearColor(0,green,nullptr,1);});cmd->end();
    uint64_t messages=info->GetNumStoredMessagesAllowedByRetrievalFilter();for(uint64_t i=0;i<messages;i++){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<unsigned char> bytes(n);auto m=reinterpret_cast<D3D11_MESSAGE *>(bytes.data());hr(info->GetMessage(i,m,&n));if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){std::cerr<<m->pDescription<<'\n';check(false,"D3D11 debug layer warning/error");}}
    std::cout<<"PASS "<<borrowed->getDescription().name<<": "<<checks<<" checks; buffer copy, zero-copy imports, caller state, graphics pixels, compute, semaphores, invalid input; debug layer clean\n";
}
int main(int argc,char **argv){try{run(argc>1 && std::strcmp(argv[1],"--warp")==0);return 0;}catch(const std::exception &e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}
