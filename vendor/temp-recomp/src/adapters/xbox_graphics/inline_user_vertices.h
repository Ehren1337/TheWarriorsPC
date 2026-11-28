/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from runtime/xdk/inline_user_vertices.h.
#pragma once
#include "inline_texture.h"
#include "../../render/native_graphics_backend.h"
#include "../../render/native_geometry/record.h"
#include "../../render/recorded_state_snapshot.h"
namespace xdk {
// Raw texture bindings must own their pixels/palettes until the queued draw
// retires. Use the same immutable geometry admission as indexed producers.
// Capture returns owned images after releasing all guest backing leases.
template<class Capture>
void DrawInlineUserVertices(gpu::VertexMemoryResolver resolve, gpu::Backend& backend,const gpu::State& source,
    uint32_t primitive,uint32_t count,const gpu::VertexBuffer& vertices,Capture&& capture){
    if(!backend.SupportsRecordedGeometry()||!gpu::HasNativeVertexLayout(source))
        throw std::logic_error("Inline user textures require owned native geometry");
    gpu::RecordedStateSnapshot publication(source,backend.StatePublicationEpoch());
    auto& state=publication.Get();
    auto textures=capture(state,backend.SampledImageStages(state));
    gpu::Assembled mesh;
    if(!gpu::AssembleNativeLayout(resolve,state,*state.vs->native_layout,primitive,0,count,nullptr,mesh,&vertices))return;
    std::array<temp_recomp::GeometryRecord::SharedPayload,8> payloads{};size_t used=0;
    if(textures)for(unsigned stage=0;stage<4;++stage){
        bool image_seen=false,palette_seen=false;
        for(unsigned prior=0;prior<stage;++prior){image_seen|=textures->images[stage]==textures->images[prior];palette_seen|=textures->palettes[stage]==textures->palettes[prior];}
        if(textures->images[stage]&&!image_seen)payloads[used++]={textures->images[stage],textures->images[stage]->RetainedBytes()};
        if(textures->palettes[stage]&&!palette_seen)payloads[used++]={textures->palettes[stage],textures->palettes[stage]->View().count*sizeof(uint32_t)};
    }
    const size_t bytes=textures?textures->bytes:0;
    auto geometry=temp_recomp::GeometryRecord::CaptureCpu(std::move(mesh),(8u<<20)+bytes,nullptr,bytes,std::span(payloads).first(used));
    state.streams={};state.Mark(&state.streams,sizeof(state.streams));
    state.Mark(&state.index_buffer,sizeof(uint32_t)*3);
    backend.DrawRecordedSnapshot(publication,count,std::move(geometry));
}
} // namespace xdk
