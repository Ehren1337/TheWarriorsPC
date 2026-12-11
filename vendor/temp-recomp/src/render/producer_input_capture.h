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
// Carried forward from the project's bundled runtime/gpu/producer_input_capture.h.
// Developer-only producer observations. Normal builds do not include this file.
#pragma once
#include "native_frame_archive.h"
#include <cstdlib>
#include <cstdio>
namespace temp_recomp {
class ProducerInputTrace {
 using Writer=archive_detail::Writer;
 static_assert(gpu::State::kBlock==64,"Update producer trace schema for the new dirty layout");
 // The header gives the dirty word count; a record header holds that many marks after its fixed 52 bytes.
 static constexpr uint32_t Words=uint32_t(gpu::State::kDirtyWords),Head=52+8*Words,Size=Head-4;
 std::filesystem::path root_;std::ofstream file_;size_t used_=0,limit_;uint32_t records_=0;
 uint32_t capture_frames_=1,remaining_frames_=1;
 bool active_=false,finished_=false,owns_lock_=false;
 void Unlock()noexcept{if(owns_lock_){std::error_code ec;std::filesystem::remove(root_/"producer-inputs.lock",ec);owns_lock_=false;}}
 static constexpr uint32_t Footer=0xffffffffu;
 void Raw(std::span<const uint8_t>bytes){if(bytes.empty())return;file_.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));if(!file_)throw std::runtime_error("Producer trace write failed");used_+=bytes.size();}
 void End(uint32_t reason)noexcept{
  if(!active_)return;
  try{Writer w(Head);w(Size,Footer,reason,records_,uint32_t(0),uint32_t(0),uint32_t(0),uint32_t(0),uint32_t(0),uint64_t(0),std::array<uint64_t,gpu::State::kDirtyWords>{},uint32_t(reason==0),uint32_t(0));Raw(w.bytes);file_.close();if(!file_)throw std::runtime_error("Producer trace close failed");active_=false;finished_=true;Unlock();
   if(reason==0)std::filesystem::rename(root_/"producer-inputs.partial",root_/"producer-inputs.bin");
  }catch(...){active_=false;finished_=true;file_.close();Unlock();}
 }
 static void StateValues(Writer&w,const gpu::State&s){
  // Explicit value fields only. No host pointers,C++ padding or shader/image data.
  auto values=s;archive_detail::Fields(w,values);
  w(s.rs,s.tss,s.vs_handle,s.index_buffer,s.index_data,s.base_vertex);
  w(bool(s.vs),bool(s.ps),bool(s.fixed_pixel));
  if(s.vs)w(bool(s.vs->native_layout),bool(s.vs->native_program));
  for(const auto&surface:{s.rt,s.zs})w(surface.header,surface.data,surface.format,surface.size,surface.native);
  for(const auto&image:s.images)w(image.description,image.identity,image.resource,image.row_alignment,uint64_t(image.bytes.size()),image.revision,bool(image.reader));
  for(const auto&palette:s.palette_views)w(palette.resource,palette.count,bool(palette.colours));
  for(const auto&stream:s.streams)w(stream.vb,stream.stride,bool(stream.data),bool(stream.window));
  w(s.textures,s.palettes);
 }
public:
 static constexpr size_t MaxBytes=64u*1024*1024;
 explicit ProducerInputTrace(std::filesystem::path root,size_t limit=MaxBytes,uint32_t frames=1):root_(std::move(root)),limit_(limit),capture_frames_(frames),remaining_frames_(frames){
  if(!root_.is_absolute()||!std::filesystem::is_directory(root_)||std::filesystem::is_symlink(root_)||!frames||frames>8||limit<100u+(frames>1?8u:0u)||limit>MaxBytes)throw std::invalid_argument("Invalid producer capture directory/budget");
  if(std::filesystem::exists(root_/"producer-inputs.bin")||std::filesystem::exists(root_/"producer-inputs.partial"))throw std::invalid_argument("Producer capture already exists");
 }
 ~ProducerInputTrace(){End(3);}
 ProducerInputTrace(const ProducerInputTrace&)=delete;ProducerInputTrace&operator=(const ProducerInputTrace&)=delete;
 static std::unique_ptr<ProducerInputTrace>FromEnvironment(){
  const char*value=std::getenv("TEMP_RECOMP_PRODUCER_INPUT_DIR");if(!value||!*value)return {};
  return std::make_unique<ProducerInputTrace>(std::filesystem::path(value),MaxBytes,FramesFromEnvironment());
 }
 static uint32_t FramesFromEnvironment(){const char*v=std::getenv("TEMP_RECOMP_PRODUCER_INPUT_FRAMES");if(!v||!*v)return 1;if(v[0]<'1'||v[0]>'8'||v[1])throw std::invalid_argument("Capture frames must be 1 through 8");return uint32_t(v[0]-'0');}
 bool FinalBoundary()const noexcept{return active_&&remaining_frames_==1;}
 bool Active()const noexcept{return active_;}
 uint32_t Records()const noexcept{return records_;}
 const std::filesystem::path&Directory()const noexcept{return root_;}
 static void ObserveState(Writer&w,const gpu::State&s){StateValues(w,s);}
 void Present()noexcept{
  if(active_){if(remaining_frames_>1)--remaining_frames_;else End(0);return;}if(finished_)return;
  try{if(!std::filesystem::is_regular_file(root_/"request"))return;
   if(!std::filesystem::create_directory(root_/"producer-inputs.lock"))throw std::runtime_error("Producer capture already owned");owns_lock_=true;
   if(std::filesystem::exists(root_/"producer-inputs.bin")||std::filesystem::exists(root_/"producer-inputs.partial"))throw std::runtime_error("Producer capture output exists");
   file_.open(root_/"producer-inputs.partial",std::ios::binary|std::ios::out);if(!file_)throw std::runtime_error("Cannot open producer capture");
   active_=true;Writer w(40);const uint8_t magic[]{'T','R','P','R','O','D','0','1'};w.Raw(magic);w(uint32_t(capture_frames_>1?2:1),uint32_t(gpu::State::kBlock),uint32_t(gpu::State::kDirtyWords),uint32_t(sizeof(gpu::State)),uint64_t(limit_));if(capture_frames_>1)w(capture_frames_,uint32_t(0));Raw(w.bytes);
  }catch(...){End(2);Unlock();finished_=true;}
 }
 // payload is consumed synchronously. Deferred streams/images are never read.
 // kind:0Draw,1Indexed,2Host,3PackedHost,4Clear;payload life:0Deferred,1CallCopy,2UntilReturn.
 uint32_t Record(uint32_t kind,std::array<uint32_t,5>args,uint32_t life,const gpu::State&s,
             const std::array<uint64_t,gpu::State::kDirtyWords>&marks,std::span<const uint8_t>payload,uint32_t flags=0)noexcept{
  if(!active_)return 0;
  try{
   if(kind>4||life>2||(kind!=3&&args[4]&&kind!=4))throw std::invalid_argument("Invalid producer record");
   if(payload.size()>MaxBytes){End(1);return 0;}
   if(flags&~1u)throw std::invalid_argument("Unknown producer flags");
   if((kind==0&&!payload.empty())||(kind==1&&payload.size()!=uint64_t(args[2])*2)||
      ((kind==2||kind==3)&&(!args[3]||uint64_t(args[2])*args[3]>payload.size()))||
      (kind==3&&(!args[4]||args[4]>0xffff||args[3]!=std::popcount(args[4])*16u))||
      (kind==4&&!payload.empty()&&payload.size()!=uint64_t(args[2])*16))throw std::invalid_argument("Invalid producer payload shape");
   Writer metadata(65536);StateValues(metadata,s);
   const uint64_t bytes=Size+metadata.bytes.size()+uint64_t(payload.size());
   if(records_>=8192||bytes>UINT32_MAX||bytes+4+Head>limit_-std::min(limit_,used_)){End(1);return 0;}
   Writer head(Head);head(uint32_t(bytes),kind,args,life,uint32_t(metadata.bytes.size()),uint64_t(payload.size()),marks,flags,uint32_t(0));
   if(head.bytes.size()!=Head)throw std::logic_error("Producer record header size");Raw(head.bytes);Raw(metadata.bytes);Raw(payload);return ++records_;
  }catch(...){End(2);return 0;}
 }
};
} // namespace temp_recomp
