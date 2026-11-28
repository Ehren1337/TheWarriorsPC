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
// Carried forward from the project's bundled runtime/gpu/geometry_input_capture.h.
// Developer-only pointer-free geometry inputs,with internal vector aliases.
#pragma once
#include "native_vertex_fetch.h"
#include "consumer_input_capture.h"
#include "native_geometry/record.h"
namespace temp_recomp {
inline size_t GeometryInputAlias(const void*data,size_t bytes,const void*base,size_t available){
 if(!data||!base)return SIZE_MAX;const auto p=reinterpret_cast<uintptr_t>(data),b=reinterpret_cast<uintptr_t>(base);return p>=b&&p-b<=available&&bytes<=available-(p-b)?size_t(p-b):SIZE_MAX;
}
inline std::vector<uint8_t> EncodeGeometryInput(const GeometryRecord&geometry,size_t limit=ConsumerInputTrace::MaxBytes){
 if(limit>ConsumerInputTrace::MaxBytes)throw std::length_error("Geometry input cap");if(geometry.Resource())return EncodeGeometryInput(*geometry.Readback(limit),limit);const auto&m=geometry.View();const size_t vertex_bytes=m.vertices.size()*sizeof(float),list_bytes=m.indices.size()*sizeof(uint32_t),index_bytes=size_t(m.index_count)*(m.index16?2:4);
 size_t size=110+(m.native_fetch?1:0);auto add=[&](size_t n){if(n>limit||size>limit-n)throw std::length_error("Geometry input budget");size+=n;};add(vertex_bytes);add(list_bytes);
 std::array<size_t,16>aliases;aliases.fill(SIZE_MAX);for(unsigned n=0;n<m.buffer_count;++n){const auto&b=m.buffers[n];aliases[n]=GeometryInputAlias(b.src,b.bytes,m.vertices.data(),vertex_bytes);add(aliases[n]!=SIZE_MAX?17:13);if(aliases[n]==SIZE_MAX)add(b.bytes);}
 const auto index_alias=m.index_count?GeometryInputAlias(m.index_src,index_bytes,m.indices.data(),list_bytes):SIZE_MAX;add(index_alias!=SIZE_MAX?9:5);if(index_alias==SIZE_MAX)add(index_bytes);
 archive_detail::Writer out(limit);out(uint32_t(m.native_fetch?2:1),m.vertices,m.indices,m.regs,m.vertex_count,m.topology,m.strip,m.pretransformed,m.decode,m.elements,m.buffer_count,m.index16,m.index_count,m.draw_count,m.base_vertex);if(m.native_fetch)out(m.native_fetch);
 for(unsigned n=0;n<m.buffer_count;++n){const auto&b=m.buffers[n];out(b.stride,b.bytes,bool(aliases[n]!=SIZE_MAX));if(aliases[n]!=SIZE_MAX)out(uint64_t(aliases[n]));else out.Blob({b.src,b.bytes});}
 out(bool(index_alias!=SIZE_MAX));if(index_alias!=SIZE_MAX)out(uint64_t(index_alias));else out.Blob({static_cast<const uint8_t*>(m.index_src),index_bytes});if(out.bytes.size()!=size)throw std::logic_error("Geometry input length accounting");return std::move(out.bytes);
}
inline std::shared_ptr<const GeometryRecord> DecodeGeometryInput(std::span<const uint8_t>bytes,size_t limit=ConsumerInputTrace::MaxBytes){
 if(limit>ConsumerInputTrace::MaxBytes||bytes.size()>limit)throw std::length_error("Geometry input cap");archive_detail::Reader in(bytes,limit);uint32_t schema;gpu::Assembled m;in(schema);if(schema!=1&&schema!=2)throw std::invalid_argument("Geometry input schema");
 in(m.vertices,m.indices,m.regs,m.vertex_count,m.topology,m.strip,m.pretransformed,m.decode,m.elements,m.buffer_count,m.index16,m.index_count,m.draw_count,m.base_vertex);if(schema==2){in(m.native_fetch);if(!m.native_fetch)throw std::invalid_argument("Noncanonical packed geometry schema");}
 if(!m.regs||!m.vertex_count||!m.buffer_count||m.buffer_count>16||uint8_t(m.topology)>2||(!m.index_count&&!m.draw_count)||m.draw_count>m.vertex_count)throw std::invalid_argument("Geometry input shape");
 std::array<std::vector<uint8_t>,16>buffers;for(unsigned n=0;n<m.buffer_count;++n){auto&b=m.buffers[n];bool alias;in(b.stride,b.bytes,alias);if(!b.bytes)throw std::invalid_argument("Empty geometry input buffer");if(alias){uint64_t offset;in(offset);const size_t available=m.vertices.size()*sizeof(float);if(offset>available||b.bytes>available-offset)throw std::invalid_argument("Geometry vertex alias exceeds vector");b.src=reinterpret_cast<const uint8_t*>(m.vertices.data())+size_t(offset);}else{buffers[n]=in.Blob();if(buffers[n].size()!=b.bytes)throw std::invalid_argument("Geometry buffer length");b.src=buffers[n].data();}}
 bool alias;in(alias);std::vector<uint8_t>indices;const size_t required=size_t(m.index_count)*(m.index16?2:4);if(alias){uint64_t offset;in(offset);const size_t available=m.indices.size()*sizeof(uint32_t);if(!required||offset>available||required>available-offset)throw std::invalid_argument("Geometry index alias exceeds vector");m.index_src=reinterpret_cast<const uint8_t*>(m.indices.data())+size_t(offset);}else{indices=in.Blob();if(indices.size()!=required)throw std::invalid_argument("Geometry index length");m.index_src=indices.empty()?nullptr:indices.data();}
 if(in.Remaining())throw std::invalid_argument("Trailing geometry input");return GeometryRecord::CaptureCpu(m,limit);
}
inline void ObserveGeometryInput(ConsumerOperationScope&scope,const GeometryRecord&geometry)noexcept{
 auto*sink=scope.sink;if(!sink||!scope.sequence||!sink->SessionActive())return;try{const auto bytes=EncodeGeometryInput(geometry,sink->RemainingPayloadBytes());sink->GeometryPayload(scope.sequence,bytes);}catch(const std::length_error&){sink->Finish(1);}catch(...){sink->Finish(2);}
}
inline std::vector<uint8_t> EncodeCopiedGeometryLayout(const gpu::Assembled&m){
 if(!m.buffer_count||m.buffer_count>16)throw std::invalid_argument("Copied geometry buffer count");archive_detail::Writer out(1024);out(uint32_t(m.native_fetch?2:1),m.regs,m.vertex_count,m.topology,m.strip,m.pretransformed,m.decode,m.elements,m.buffer_count,m.index16,m.index_count,m.draw_count,m.base_vertex);if(m.native_fetch)out(m.native_fetch);for(unsigned n=0;n<m.buffer_count;++n)out(m.buffers[n].stride,m.buffers[n].bytes);return std::move(out.bytes);
}
inline std::shared_ptr<const GeometryRecord> DecodeCopiedGeometryInput(std::span<const uint8_t>layout,const std::vector<std::vector<uint8_t>>&buffers,std::span<const uint8_t>indices,size_t limit=GeometryRecord::DefaultLimit){
 if(layout.size()>1024||limit>GeometryRecord::DefaultLimit)throw std::length_error("Copied geometry cap");archive_detail::Reader in(layout,1024);uint32_t schema;gpu::Assembled m;in(schema,m.regs,m.vertex_count,m.topology,m.strip,m.pretransformed,m.decode,m.elements,m.buffer_count,m.index16,m.index_count,m.draw_count,m.base_vertex);if(schema==2){in(m.native_fetch);if(!m.native_fetch)throw std::invalid_argument("Noncanonical packed copied schema");}if((schema!=1&&schema!=2)||m.buffer_count>16||m.buffer_count!=buffers.size())throw std::invalid_argument("Copied geometry layout/count");
 for(unsigned n=0;n<m.buffer_count;++n){in(m.buffers[n].stride,m.buffers[n].bytes);if(buffers[n].size()!=m.buffers[n].bytes)throw std::invalid_argument("Copied vertex upload length");m.buffers[n].src=buffers[n].data();}if(in.Remaining()||indices.size()!=uint64_t(m.index_count)*(m.index16?2u:4u))throw std::invalid_argument("Copied index upload/layout length");m.index_src=indices.empty()?nullptr:indices.data();return GeometryRecord::CaptureCpu(m,limit);
}
inline void ObserveCopiedGeometryLayout(const gpu::Assembled&m)noexcept{
 if(!ObservingConsumerInput())return;auto&scope=*consumer_input_scope;try{const auto bytes=EncodeCopiedGeometryLayout(m);scope.sink->CopiedGeometryLayout(scope.ticket,bytes);}catch(...){scope.sink->Finish(2);}
}
} // namespace temp_recomp
