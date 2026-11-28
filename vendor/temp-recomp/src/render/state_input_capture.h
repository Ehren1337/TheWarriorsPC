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
// Carried forward from the project's bundled runtime/gpu/state_input_capture.h.
// Developer-only native values and explicit unresolved resource references.
#pragma once
#include "consumer_input_capture.h"
namespace temp_recomp {
inline constexpr size_t NativeStateValueBytes=5857;
struct StateTargetReference{uint32_t header=0,data=0,format=0,size=0;gpu::SurfaceDescription native;uint32_t resource=0,storage=0;};
struct StateImageReference{gpu::ImageDescription description;uint32_t identity=0,resource=0,row_alignment=0;uint64_t bytes=0,revision=0,layout=0;bool reader=false,bound=false;};
struct StatePaletteReference{uint32_t resource=0,count=0;bool bound=false;};
struct StateStreamReference{uint32_t resource=0,stride=0;bool bound=false,window=false;};
struct StateInputReferences{
 std::array<StateTargetReference,2>targets;std::array<StateImageReference,4>images;std::array<StatePaletteReference,4>palettes;std::array<StateStreamReference,16>streams;
 std::array<uint32_t,4>source_textures{},source_palettes{};uint32_t index_buffer=0,index_data=0,base_vertex=0,vs_handle=0;
};
struct NativeStateInput{gpu::State values;StateInputReferences references;uint32_t schema=2;};
template<class A>inline void StateInputReferenceFields(A&io,StateInputReferences&r){
 for(auto&t:r.targets)io(t.header,t.data,t.format,t.size,t.native,t.resource,t.storage);
 for(auto&i:r.images)io(i.description,i.identity,i.resource,i.row_alignment,i.bytes,i.revision,i.layout,i.reader,i.bound);
 for(auto&p:r.palettes)io(p.resource,p.count,p.bound);for(auto&s:r.streams)io(s.resource,s.stride,s.bound,s.window);
 io(r.source_textures,r.source_palettes,r.index_buffer,r.index_data,r.base_vertex,r.vs_handle);
}
inline NativeStateInput CaptureNativeStateInput(const gpu::State&s){
 gpu::ValidateNativeDrawPrograms(s);NativeStateInput out;out.values=s;auto&r=out.references;for(unsigned n=0;n<2;++n){const auto&t=n?s.zs:s.rt;r.targets[n]={t.header,t.data,t.format,t.size,t.native,gpu::SurfaceResource(t),uint32_t((gpu::SurfaceStorageBound(t.storage)?1:0)|(gpu::SurfaceMirrorBound(t.storage)?2:0))};}
 for(unsigned n=0;n<4;++n){const auto&i=s.images[n];r.images[n]={i.description,i.identity,i.resource,i.row_alignment,uint64_t(i.bytes.size()),i.revision,i.layout_token,bool(i.reader),gpu::ImageBound(i)};const auto&p=s.palette_views[n];r.palettes[n]={p.resource,p.count,bool(p.colours)};}
 for(unsigned n=0;n<16;++n){const auto&t=s.streams[n];r.streams[n]={t.vb,t.stride,bool(t.data),bool(t.window)};}r.source_textures=s.textures;r.source_palettes=s.palettes;r.index_buffer=s.index_buffer;r.index_data=s.index_data;r.base_vertex=s.base_vertex;r.vs_handle=s.vs_handle;
 auto&v=out.values;v.rt={};v.zs={};v.images={};v.palette_views={};v.streams={};v.textures={};v.palettes={};v.rs={};v.tss={};v.index_buffer=v.index_data=v.base_vertex=v.vs_handle=0;return out;
}
inline std::vector<uint8_t> EncodeNativeStateInput(const NativeStateInput&input,size_t limit=2u<<20){
 if(limit>(2u<<20))throw std::length_error("Native state input cap");archive_detail::Writer scalar(65536),program(1u<<20),references(65536);auto values=input.values;if((input.schema!=1&&input.schema!=2)||(input.schema==1&&values.surface_clip!=gpu::SurfaceClip{}))throw std::invalid_argument("Native state input schema/clip");scalar.version=input.schema;archive_detail::Fields(scalar,values);if(scalar.bytes.size()!=(input.schema==1?5840:NativeStateValueBytes))throw std::logic_error("Update native state scalar schema");auto refs=input.references;StateInputReferenceFields(references,refs);
 program(uint32_t(1),bool(values.vs));if(values.vs){const auto&vs=*values.vs;if(!vs.native_layout)throw std::invalid_argument("State input lacks native vertex layout");program(vs.native_layout->Description(),bool(vs.native_program));if(vs.native_program){const auto count=vs.native_program->Size();if(count>4096)throw std::length_error("State input instruction cap");program.Count(count);for(size_t n=0;n<count;++n)program(vs.native_program->Read(n));}}
 program(bool(values.ps));if(values.ps){if(!values.ps->native_combiner)throw std::invalid_argument("State input lacks native pixel program");program(values.ps->native_combiner->Description());}program(bool(values.fixed_pixel));if(values.fixed_pixel)program(values.fixed_pixel->Description());
 const size_t required=16+scalar.bytes.size()+program.bytes.size()+references.bytes.size();if(required>limit)throw std::length_error("State input remaining budget");archive_detail::Writer out(limit);out(input.schema);out.Blob(scalar.bytes);out.Blob(program.bytes);out.Blob(references.bytes);return std::move(out.bytes);
}
inline NativeStateInput DecodeNativeStateInput(std::span<const uint8_t>bytes,size_t limit=2u<<20){
 if(limit>(2u<<20)||bytes.size()>limit)throw std::length_error("Native state input cap");archive_detail::Reader in(bytes,limit);uint32_t schema;in(schema);if(schema!=1&&schema!=2)throw std::invalid_argument("Native state input schema");auto part=[&](size_t cap){const auto size=in.Count(uint32_t(cap));return in.Raw(size);};auto scalars=part(65536),program=part(1u<<20),references=part(65536);if(in.Remaining())throw std::invalid_argument("Trailing native state input");if(scalars.size()!=(schema==1?5840:NativeStateValueBytes))throw std::invalid_argument("Native state scalar layout");NativeStateInput out;out.schema=schema;archive_detail::Reader values(scalars,65536);values.version=schema;archive_detail::Fields(values,out.values);if(values.Remaining())throw std::invalid_argument("Trailing native state scalar values");archive_detail::Reader refs(references,65536);StateInputReferenceFields(refs,out.references);if(refs.Remaining())throw std::invalid_argument("Trailing native state references");for(const auto&t:out.references.targets)if(t.storage&~3u)throw std::invalid_argument("State target storage flags");
 archive_detail::Reader p(program,1u<<20);bool present;p(schema,present);if(schema!=1)throw std::invalid_argument("Native state program schema");if(present){auto vs=std::make_shared<gpu::VertexShader>();gpu::VertexLayoutDescription layout;p(layout);vs->native_layout=gpu::CreateVertexLayout(layout);p(present);if(present){const auto n=p.Count(4096);p.Allocate(size_t(n)*sizeof(gpu::VertexInstruction));std::vector<gpu::VertexInstruction>code(n);for(auto&i:code)p(i);vs->native_program=gpu::CreateNativeVertexProgram(code);}out.values.vs=std::move(vs);}
 p(present);if(present){gpu::PixelCombinerDescription d;p(d);out.values.ps=std::make_shared<gpu::PixelShader>();out.values.ps->native_combiner=gpu::CreateNativePixelCombiner(d);}p(present);if(present){gpu::FixedPixelDescription d;p(d);out.values.fixed_pixel=gpu::CreateFixedPixelProgram(d);}if(p.Remaining())throw std::invalid_argument("Trailing native state programs");return out;
}
// Narrow native replay entry:unresolved texture/palette and CPU backing reject.
// Vertex/index data comes from a separate immutable GeometryRecord.
inline gpu::State RebindUntexturedStateInput(const NativeStateInput&input,const gpu::Surface&rt,const gpu::Surface&zs={}){
 const auto&r=input.references;for(unsigned n=0;n<4;++n)if(r.images[n].bound||r.palettes[n].bound||r.source_textures[n]||r.source_palettes[n])throw std::invalid_argument("State input needs explicit texture/palette resolution");
 for(unsigned n=0;n<2;++n){const auto&source=r.targets[n];const auto&target=n?zs:rt;const bool bound=source.native.identity||source.header;if(source.storage)throw std::invalid_argument("State input CPU surface backing unresolved");if(bound!=gpu::SurfaceBound(target)||(bound&&(!gpu::SurfaceDescribed(source.native)||!gpu::SurfaceDescribed(target.native)||source.native.width!=target.native.width||source.native.height!=target.native.height||gpu::SurfaceStorageBound(target.storage)||gpu::SurfaceMirrorBound(target.storage))))throw std::invalid_argument("State input target binding mismatch");if(bound)gpu::ValidateNativeSurface(target,true,n!=0);}
 auto state=input.values;state.rt=rt;state.zs=zs;state.images={};state.palette_views={};state.streams={};state.textures={};state.palettes={};state.rs={};state.tss={};state.index_buffer=state.index_data=state.base_vertex=state.vs_handle=0;return state;
}
inline void ObserveNativeStateInput(ConsumerOperationScope&scope,const gpu::State&state)noexcept{
 auto*sink=scope.sink;if(!sink||!scope.sequence||!sink->SessionActive())return;try{const auto input=CaptureNativeStateInput(state);const auto bytes=EncodeNativeStateInput(input,std::min<size_t>(2u<<20,sink->RemainingPayloadBytes()));sink->StatePayload(scope.sequence,scope.opcode,bytes);}catch(const std::length_error&){sink->Finish(1);}catch(...){sink->Finish(2);}
}
} // namespace temp_recomp
