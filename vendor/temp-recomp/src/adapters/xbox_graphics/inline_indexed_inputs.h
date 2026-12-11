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
// Carried forward from runtime/xdk/inline_indexed_inputs.h.
#pragma once
#include "vertex_layout_source.h"
#include "../../render/vertex_assembly.h"
#include "../../render/native_vertex_fetch.h"
#include "../../render/geometry_source_cache.h"
#include "../../render/complete_vertex_row.h"
#include "../../render/native_vertex_slots.h"
#include <bit>
#include <algorithm>
#include <array>
#include <span>
#include <vector>
#include <optional>
#include <cstdlib>
#include <cstring>
namespace xdk {
struct SourceVertexArrayFormat {
 gpu::VertexFormat type;
 uint8_t bytes;
};
inline constexpr auto kUnsupportedSourceVertexFormat=static_cast<gpu::VertexFormat>(UINT8_MAX);
inline constexpr auto kSourceVertexArrayFormats=[] {
 std::array<SourceVertexArrayFormat,256> formats{};
 for(unsigned code=0;code<formats.size();++code){
  auto type=gpu::VertexFormat::None;
  if(!DecodeVertexFormat(code,type))type=kUnsupportedSourceVertexFormat;
  formats[code]={type,gpu::StorageOf(type).bytes};
 }
 return formats;
}();
// Qualified current values from completed source indexed submissions. Other
// producers invalidate these until their carryover contract is implemented;
// unknown values never become guessed zero/default inputs.
class IndexedAttributeCarryover {
 std::array<std::array<float,4>,16> values_{};uint16_t known_=0;
public:
 uint16_t Known()const{return known_;}
 void Invalidate(uint16_t mask=0xffff){known_&=uint16_t(~mask);}
 const std::array<float,4>&Value(unsigned slot)const{return values_.at(slot);}
 void Set(unsigned slot,std::array<float,4> value){values_.at(slot)=value;known_|=uint16_t(1u<<slot);}
};
// Physical source-array overrides and existing native API inputs share one
// per-attribute plan. No source headers are exposed to the recorded renderer.
class InlineVertexInputs {
 std::array<uint32_t,16>formats_{},offsets_{};uint16_t fm_=0,om_=0;
public:
 struct Span{uint32_t physical=0,stride=0,bytes=0;};
 struct Plan{
  gpu::VertexLayoutDescription layout;std::array<Span,16>spans{};uint16_t constants=0,used=0,source_slots=0;
  // Caller already validated each original source span. Combine only an
  // odd-stride row whose complete bytes are declared,retaining an original
  // validated base/span. Original Plan still owns carryover reads.
  std::optional<Plan> PackedRows()const{
   if(constants)return {};unsigned root=16;uint32_t stride=0,base=UINT32_MAX;
   for(unsigned n=0;n<16;++n)if(spans[n].stride){
    if(!stride)stride=spans[n].stride;else if(stride!=spans[n].stride)return {};
    if(spans[n].physical<base){root=n;base=spans[n].physical;}
   }
   if(root==16||!(stride&3))return {};
   std::array<std::pair<uint32_t,uint32_t>,16>fields{};std::array<uint32_t,16>offsets{};size_t count=0;
   for(unsigned n=0;n<16;++n){const auto&in=layout.inputs[n];if(in.type==gpu::VertexFormat::None)continue;
    if(in.stream<0||in.stream>=16)return {};const auto&span=spans[in.stream];
    const uint64_t offset=uint64_t(span.physical)-base+in.offset;
    if(span.stride!=stride||span.bytes!=spans[root].bytes||offset>UINT16_MAX)return {};
    offsets[n]=uint32_t(offset);fields[count++]={uint32_t(offset),gpu::StorageOf(in.type).bytes};
   }
   if(!temp_recomp::CompletePackedVertexRow(std::span(fields).first(count),stride))return {};
   Plan p=*this;p.spans={};p.spans[root]=spans[root];p.source_slots=uint16_t(1u<<root);p.layout.stream_stride={};p.layout.stream_stride[root]=stride;
   for(unsigned n=0;n<16;++n)if(p.layout.inputs[n].type!=gpu::VertexFormat::None){p.layout.inputs[n].stream=int(root);p.layout.inputs[n].offset=offsets[n];}
   return p;
  }
  // Reuse one ORIGINAL validated row only when all native typed fields cover
  // it exactly. No partial grouping,widened formats,padding or payload search.
  std::optional<Plan> TypedRows()const{
   const auto&plan=*this;
   if(plan.constants)return {};
   std::array<temp_recomp::NativeVertexRowField,16>fields{};std::array<unsigned,16>registers{};unsigned count=0;
   for(unsigned r=0;r<16;++r){const auto&in=plan.layout.inputs[r];if(in.type==gpu::VertexFormat::None)continue;
    if(in.stream<0||in.stream>=16||in.offset)return {};
    const auto&source=plan.spans[in.stream];const auto width=[](gpu::VertexFormat type)->uint32_t{switch(type){case gpu::VertexFormat::None:case gpu::VertexFormat::Snorm16x3:case gpu::VertexFormat::Unorm8x3:case gpu::VertexFormat::Sint16x3:return 0u;default:return gpu::StorageOf(type).bytes;}}(in.type);if(!width)return {};
    fields[count]={source.physical,source.stride,source.bytes,width};registers[count++]=r;
   }
   const auto row=temp_recomp::DescribeNativeVertexRow(std::span(fields).first(count));if(!row)return {};
   unsigned root=16;for(unsigned n=0;n<count;++n)if(fields[n].source==row->source){root=unsigned(plan.layout.inputs[registers[n]].stream);break;}
   if(root==16)return {};
   auto result=plan;result.spans={};result.spans[root]=plan.spans[root];result.source_slots=uint16_t(1u<<root);result.layout.stream_stride={};result.layout.stream_stride[root]=row->stride;
   for(unsigned n=0;n<count;++n)result.layout.inputs[registers[n]]={int(root),row->offsets[n],plan.layout.inputs[registers[n]].type};
   return result;
  }
  Plan Coalesced()const{
   Plan p=*this;p.source_slots=0;std::array<uint32_t,16>ends{};
   for(const auto&in:p.layout.inputs)if(in.stream>=0&&in.stream<16&&in.type!=gpu::VertexFormat::None){
    const auto bytes=gpu::StorageOf(in.type).bytes;
    if(!bytes||uint64_t(in.offset)+bytes>UINT32_MAX)throw std::invalid_argument("Invalid coalesced input field");
    ends[in.stream]=std::max(ends[in.stream],in.offset+bytes);
   }
   for(unsigned i=0;i<16;++i){
    const auto a=p.spans[i];if(a.stride)p.source_slots|=uint16_t(1u<<i);
    if(!a.stride||(a.stride&3)||!ends[i]||ends[i]>a.stride)continue;
    for(unsigned j=0;j<i;++j){
     auto&b=p.spans[j];if(b.stride!=a.stride||b.bytes!=a.bytes||!ends[j]||ends[j]>b.stride)continue;
     const auto base=std::min(a.physical,b.physical),ai=a.physical-base,bj=b.physical-base;
     if((ai&3)||(bj&3)||uint64_t(ai)+ends[i]>a.stride||uint64_t(bj)+ends[j]>a.stride)continue;
     for(auto&in:p.layout.inputs){
      if(in.stream==int(i)){in.stream=int(j);in.offset+=ai;}
      else if(in.stream==int(j))in.offset+=bj;
     }
     b.physical=base;ends[j]=std::max(ai+ends[i],bj+ends[j]);
     p.spans[i]={};p.source_slots&=uint16_t(~(1u<<i));p.layout.stream_stride[i]=0;ends[i]=0;break;
    }
   }
   return p;
  }
 };
 void Reset(){fm_=om_=0;}
 void ApiStreams(){om_=0;}
 bool Write(uint32_t method,uint32_t value){
  if(method>=0x1720&&method<0x1760){auto i=(method-0x1720)/4;offsets_[i]=value;om_|=uint16_t(1u<<i);return true;}
  if(method>=0x1760&&method<0x17a0){auto i=(method-0x1760)/4;formats_[i]=value;fm_|=uint16_t(1u<<i);return true;}
  return false;
 }
 // Complete incrementing array-state packets contain only raw offsets/formats.
 // The caller validates source backing/dependencies and primitive/trace context.
 bool WritePacket(uint32_t head,std::span<const uint8_t>bytes){
  const uint32_t first=head&0x1ffcu,words=(head>>18)&0x7ffu;
  if(head!=((words<<18)|first)||words<2||first<0x1720||first>=0x17a0||
     words>(0x17a0-first)/4||bytes.size()!=size_t(words)*4)return false;
  if constexpr(std::endian::native!=std::endian::little)return false;
  uint32_t slot=(first-0x1720)/4,count=words;size_t source=0;
  if(slot<16){
   const auto n=std::min(count,16-slot);
   std::memcpy(offsets_.data()+slot,bytes.data(),size_t(n)*4);
   om_|=uint16_t(((uint32_t(1)<<n)-1)<<slot);
   source=size_t(n)*4;count-=n;slot+=n;
  }
  if(count){
   slot-=16;std::memcpy(formats_.data()+slot,bytes.data()+source,size_t(count)*4);
   fm_|=uint16_t(((uint32_t(1)<<count)-1)<<slot);
  }
  return true;
 }
 // Inline-array words follow the enabled source register formats, not
 // necessarily the currently selected API declaration. Offsets and DMA strides
 // apply to fetched arrays; inline data packs enabled word-aligned attributes.
 gpu::VertexLayoutDescription InlineLayout(const gpu::VertexLayoutDescription&fallback)const{
  gpu::VertexLayoutDescription layout;layout.pretransformed=fallback.pretransformed;uint32_t stride=0;
  for(unsigned i=0;i<16;++i){auto type=fallback.inputs[i].type;
   if((fm_>>i&1)&&!DecodeVertexFormat(formats_[i]&255,type))throw std::invalid_argument("Unsupported inline source vertex format");
   if(type==gpu::VertexFormat::None)continue;
   const auto bytes=gpu::StorageOf(type).bytes;
   if(!bytes||(bytes&3))throw std::invalid_argument("Inline source vertex attribute is not word-aligned");
   layout.inputs[i]={0,stride,type};stride+=bytes;
  }
  if(!stride||layout.inputs[0].type==gpu::VertexFormat::None)throw std::invalid_argument("Inline source vertices have no position");
  layout.stream_stride[0]=stride;return layout;
 }
 template<class Read,class Physical,class ContainsVirtual,class ContainsPhysical>
 Plan Describe(const gpu::State&s,uint32_t lo,uint32_t hi,uint32_t low,uint32_t physical,Read&&read,Physical&&to_physical,ContainsVirtual&&contains_virtual,ContainsPhysical&&contains_physical,uint16_t current=0,uint32_t rebase=0,bool api_arrays=false)const{
  if(hi<lo||rebase>lo||!gpu::HasNativeVertexLayout(s)||(gpu::UsesProgrammableVertexShader(s)&&!gpu::HasNativeVertexProgram(s)))
   throw std::invalid_argument("Indexed source draw requires a native declaration and qualified execution mode");
  Plan p;const auto&native=s.vs->native_layout->Description();uint16_t available=0,declared=0;size_t total=0;
  for(unsigned i=0;i<16;++i){
   const auto&in=native.inputs[i];const bool source_format=bool(fm_>>i&1);
   if(in.stream>=0&&in.type!=gpu::VertexFormat::None)declared|=uint16_t(1u<<i);
   const auto source=source_format?kSourceVertexArrayFormats[uint8_t(formats_[i])]:
       SourceVertexArrayFormat{in.stream>=0?in.type:gpu::VertexFormat::None,0};
   const auto type=source.type;
   if(type==kUnsupportedSourceVertexFormat)throw std::invalid_argument("Unsupported source vertex-array format");
   if(type==gpu::VertexFormat::None)continue;
   uint32_t address=0,stride=source_format?formats_[i]>>8:0;
   if(om_>>i&1){address=offsets_[i];if(address&0x80000000u)throw std::invalid_argument("Source vertex DMA-B offsets are unqualified");}
   else{
    if(in.stream<0||in.stream>=16)throw std::invalid_argument("Source vertex array has no mapped offset/native stream");
    const auto&stream=s.streams[in.stream];
    if(stream.data||!stream.vb||!contains_virtual(stream.vb,8))throw std::invalid_argument("Source indexed stream resource is unavailable");
    const uint64_t base=to_physical(read(stream.vb+4));
    if(base+in.offset>UINT32_MAX)throw std::out_of_range("Native source attribute address overflow");
    address=uint32_t(base+in.offset);
   }
   if(!source_format&&in.stream>=0&&in.stream<16){const auto&stream=s.streams[in.stream];stride=stream.stride?stream.stride:native.stream_stride[in.stream];}
   if(!stride||stride>65535)throw std::invalid_argument("Source indexed stride/constant array is unqualified");
   const uint32_t element=source_format?source.bytes:gpu::StorageOf(type).bytes;
   const uint64_t begin=uint64_t(address)+uint64_t(lo)*stride;
   const uint64_t bytes=std::max(uint64_t(hi-lo+1)*stride,uint64_t(hi-lo)*stride+element);
   if(!element||address<low||begin>physical||bytes>physical-begin||bytes>(8u<<20)||total>(8u<<20)-bytes)
    throw std::out_of_range("Source indexed vertex span exceeds mapped/bounded RAM");
   total+=size_t(bytes);p.layout.inputs[i]={int32_t(i),0,type};p.layout.stream_stride[i]=stride;
   p.spans[i]={uint32_t(uint64_t(address)+uint64_t(rebase)*stride),stride,uint32_t(bytes)};available|=uint16_t(1u<<i);
   if(!contains_physical(uint32_t(begin),uint32_t(bytes)))throw std::invalid_argument("Source indexed vertex span is unmapped");
  }
  uint16_t used=0;
  // FVF DRAW_ARRAYS uses the same declared/default-input contract as
  // DrawVertices, including source system programs forwarding undeclared
  // outputs. Array overrides add actual inputs; disabled declared inputs still
  // require qualified current values. Custom shader declarations keep the
  // stricter program-input rule below.
  if(api_arrays&&!(s.vs_handle&1)){
   if(!(declared&1))throw std::invalid_argument("FVF source arrays require a declared position");
   used=available|declared;
  }else if(gpu::HasNativeVertexProgram(s)){
   if(!gpu::VertexInputUsage(*s.vs->native_program,used))throw std::invalid_argument("Unqualified source indexed native program inputs");
   // With an FVF selected the program is the library's own. It also forwards
   // outputs the FVF does not have, which DrawVertices leaves without a source.
   if(!(s.vs_handle&1)&&(declared&1))used&=uint16_t(available|declared|current);
  }else{
   // A declaration without a program selects the existing native fixed
   // pipeline. Keep every declared/raw input,including qualified current
   // values. Never invent missing position or silently drop a declaration.
   if(!(declared&1))throw std::invalid_argument("Fixed source indexed declaration has no position");
   used=available|declared;
  }
  if(!available||(used&~available&~current))throw std::invalid_argument("Source indexed current/default attributes are unqualified");
  p.used=used;p.constants=uint16_t(used&~available);p.source_slots=available;
  temp_recomp::VisitNativeVertexSlots(p.constants,[&](unsigned i){
   p.layout.inputs[i]={int32_t(i),0,gpu::VertexFormat::Float4};
   p.layout.stream_stride[i]=0; // One immutable current value for every index.
  });
  return p;
 }
};
// Stack identity: exact source/layout/current-value bits; no per-draw key heap.
struct IndexedGeometryIdentity {
 std::array<uint32_t,133>words{};size_t count=0;uint32_t first=0,bytes=0;
 std::span<const uint32_t>Key()const{return {words.data(),count};}
 IndexedGeometryIdentity(const InlineVertexInputs::Plan&plan,const IndexedAttributeCarryover&current,uint32_t primitive,uint16_t lo,uint32_t policy){
  auto add=[&](uint32_t value){words.at(count++)=value;};
  add(primitive);add(plan.used);add(plan.constants);add(_mm_getcsr()&0xffc0u);add(policy);
  uint64_t begin=UINT64_MAX,end=0;
  for(unsigned slot=0;slot<16;++slot){
   const auto&span=plan.spans[slot];add(span.physical);add(span.stride);add(span.bytes);add(uint32_t(plan.layout.inputs[slot].type));
   if(span.stride){const auto at=uint64_t(span.physical)+uint64_t(lo)*span.stride;begin=std::min(begin,at);end=std::max(end,at+span.bytes);}
   if(plan.constants>>slot&1)for(float value:current.Value(slot))add(std::bit_cast<uint32_t>(value));
  }
  if(end>begin&&end-begin<=(8u<<20)&&end<=UINT32_MAX){first=uint32_t(begin);bytes=uint32_t(end-begin);}
 }
};
inline temp_recomp::GeometrySourceCache&IndexedGeometryCache(){static temp_recomp::GeometrySourceCache cache;return cache;}
inline bool CompleteTypedVertexRowsEnabled(){
 static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_COMPLETE_TYPED_ROWS");
  if(v&&!std::strcmp(v,"0"))return false;
  if(!v||!std::strcmp(v,"1"))return true;
  throw std::invalid_argument("TEMP_RECOMP_COMPLETE_TYPED_ROWS must be0or1");}();
 return enabled;
}
inline bool CoalescedIndexedStreamsEnabled(){
 static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_COALESCE_INDEXED_STREAMS");
  if(!v||!std::strcmp(v,"0"))return false;
  if(!std::strcmp(v,"1"))return true;
  throw std::invalid_argument("TEMP_RECOMP_COALESCE_INDEXED_STREAMS must be 0 or 1");}();
 return enabled;
}
class InlineIndexBatch {
 std::vector<uint16_t>indices_;
 uint32_t base_=0,array_end_=0; // Exclusive upper bound; zero for element packets.
public:
 static constexpr size_t Limit=1u<<20;
 void Reset(){indices_.clear();base_=0;array_end_=0;}
 uint32_t VertexBase()const{return base_;}
 bool Arrays()const{return array_end_!=0;}
 bool Empty()const{return indices_.empty();}
 std::span<const uint16_t> Indices()const{return indices_;}
 gpu::PreparedIndexRange16 PrepareRange()const{
  // Every accepted array range emits all its indices. After any rebasing,
  // at least one index is zero and the last possible index is end-base-1.
  if(Arrays()&&!Empty())return {indices_,uint16_t(array_end_-base_-1)};
  return gpu::PreparedIndexRange16(indices_);
 }
 // Bounded encoded packet bytes may be unaligned. Copy into the same owned
 // index vector before the caller releases its source backing lease.
 void AppendPackedBytes(std::span<const uint8_t>bytes){
  if(bytes.size()&3)throw std::invalid_argument("Packed source index packet is not word-sized");
  const size_t count=bytes.size()/2;
  if(count&&Arrays())throw std::invalid_argument("Mixed array/element source primitive");
  if(count>Limit-indices_.size())throw std::length_error("Source indexed primitive exceeds bounded index count");
  const auto needed=indices_.size()+count;
  if(needed>indices_.capacity())indices_.reserve(std::min(Limit,std::max(needed,std::max<size_t>(256,indices_.capacity()*2))));
  const auto old=indices_.size();indices_.resize(needed);
  if constexpr(std::endian::native==std::endian::little){if(!bytes.empty())std::memcpy(indices_.data()+old,bytes.data(),bytes.size());}
  else for(size_t n=0;n<bytes.size()/4;++n){uint32_t value;std::memcpy(&value,bytes.data()+n*4,4);indices_[old+n*2]=uint16_t(value);indices_[old+n*2+1]=uint16_t(value>>16);}
 }
 // DRAW_ARRAYS retains the full24-bit first vertex. Relative16-bit indices
 // share the existing owned assembly path and preserve strips across packets.
 // The qualified primitive span is at most65536vertices;never truncate starts.
 void AppendArrays(std::span<const uint32_t>words){
  if(words.empty())return;
  if(!indices_.empty()&&!Arrays())throw std::invalid_argument("Mixed element/array source primitive");
  uint32_t low=indices_.empty()?0xffffffu:base_;
  uint32_t end=indices_.empty()?0:array_end_;
  size_t count=0;
  for(uint32_t word:words){const uint32_t first=word&0xffffffu,n=(word>>24)+1;
   if(uint64_t(first)+n>0x1000000u)throw std::out_of_range("Source array range exceeds24-bit vertex address");
   low=std::min(low,first);end=std::max(end,first+n);count+=n;
   if(count>Limit-indices_.size())throw std::length_error("Source array primitive exceeds bounded index count");
  }
  if(end-low>65536)throw std::out_of_range("Source array span exceeds native16-bit relative capture contract");
  const size_t needed=indices_.size()+count;
  if(needed>indices_.capacity())indices_.reserve(std::min(Limit,std::max(needed,std::max<size_t>(256,indices_.capacity()*2))));
  const uint32_t shift=indices_.empty()?0:base_-low;
  if(shift)for(auto&index:indices_)index=uint16_t(index+shift);
  base_=low;array_end_=end;
  const auto old=indices_.size();
  indices_.resize(needed);
  auto* output=indices_.data()+old;
  for(uint32_t word:words){
   const uint32_t first=(word&0xffffffu)-base_,n=(word>>24)+1;
   for(uint32_t i=0;i<n;++i)output[i]=uint16_t(first+i);
   output+=n;
  }
 }
 void Append(std::span<const uint32_t>words,bool wide){
  const size_t count=words.size()*(wide?1:2);
  if(count&&Arrays())throw std::invalid_argument("Mixed array/element source primitive");
  if(count>Limit-indices_.size())throw std::length_error("Source indexed primitive exceeds bounded index count");
  if(wide)for(auto v:words)if(v>65535)throw std::out_of_range("Wide source index exceeds native16-bit capture contract");
  const auto needed=indices_.size()+count;
  if(needed>indices_.capacity())indices_.reserve(std::min(Limit,std::max(needed,std::max<size_t>(256,indices_.capacity()*2))));
  const auto old=indices_.size();indices_.resize(needed);
  if(wide){for(size_t n=0;n<words.size();++n)indices_[old+n]=uint16_t(words[n]);}
  else if constexpr(std::endian::native==std::endian::little){
   if(!words.empty())std::memcpy(indices_.data()+old,words.data(),words.size_bytes());
  }else for(size_t n=0;n<words.size();++n){indices_[old+n*2]=uint16_t(words[n]);indices_[old+n*2+1]=uint16_t(words[n]>>16);}
 }
};
}
