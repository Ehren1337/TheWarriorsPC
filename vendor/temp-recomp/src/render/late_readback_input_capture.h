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
// Carried forward from the project's bundled runtime/gpu/late_readback_input_capture.h.
// Developer-only journal. Backend's existing late_lock_ serializes both callers.
// Borrowed mapped rows are streamed before Unmap; no pointer or padding is saved.
#pragma once
#include "native_frame_archive.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <span>
namespace temp_recomp {
struct LateReadbackInput {
 uint32_t kind=0,identity=0,reason=0,requested=0,generation=0,width=0,height=0,pitch=0,capacity=0,row_pitch=0,flags=0,slot=UINT32_MAX,next=0;
 uint32_t source_session=0,source_sequence=0,source_phase=0;
 uint64_t done=0,now=0,before=0,after=0;
 std::array<uint64_t,3>fences{},frames{};
};
class LateReadbackInputTrace {
 std::filesystem::path root_;std::ofstream file_;size_t used_=0,limit_;uint32_t events_=0;bool active_=false,locked_=false;
 void Unlock()noexcept{if(locked_){std::error_code e;std::filesystem::remove(root_/"late-readbacks.lock",e);locked_=false;}}
 void Raw(std::span<const uint8_t>v){file_.write(reinterpret_cast<const char*>(v.data()),std::streamsize(v.size()));if(!file_)throw std::runtime_error("Late readback journal write failed");used_+=v.size();}
public:
 static constexpr size_t MaxBytes=64u<<20;
 explicit LateReadbackInputTrace(const std::filesystem::path&root,size_t limit=MaxBytes):root_(root),limit_(limit){
  try{if(!root_.is_absolute()||!std::filesystem::is_directory(root_)||std::filesystem::is_symlink(root_)||limit<256||limit>MaxBytes)throw std::invalid_argument("Late readback journal directory/budget");
   if(!std::filesystem::create_directory(root_/"late-readbacks.lock"))throw std::invalid_argument("Late readback journal already owned");locked_=true;
   if(std::filesystem::exists(root_/"late-readbacks.bin")||std::filesystem::exists(root_/"late-readbacks.partial"))throw std::invalid_argument("Late readback journal exists");
   file_.open(root_/"late-readbacks.partial",std::ios::binary|std::ios::out);if(!file_)throw std::runtime_error("Cannot open late readback journal");active_=true;archive_detail::Writer w(32);w.Raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>("TRLATE01"),8));w(uint32_t(4),uint32_t(0),uint64_t(limit_),uint64_t(0));Raw(w.bytes);
  }catch(...){Finish(2);Unlock();throw;}
 }
 ~LateReadbackInputTrace(){Finish(0);Unlock();}
 LateReadbackInputTrace(const LateReadbackInputTrace&)=delete;
 void Observe(const LateReadbackInput&v,std::span<const uint8_t>mapped={},uint32_t source_pitch=0)noexcept{
  if(!active_)return;
  try{const uint64_t row=uint64_t(v.width)*4,bytes=v.kind==2&&v.reason==0?row*v.height:0;
   if(v.source_phase>1||(!v.source_session&&(v.source_sequence||v.source_phase))||(v.source_phase&&!v.source_sequence)||v.kind<1||v.kind>3||(v.kind<3&&v.reason>6)||v.flags&~3u||v.slot!=UINT32_MAX&&v.slot>=3||v.next>=3||v.capacity>MaxBytes||v.width>=16384||v.height>=16384||bytes>MaxBytes||(bytes&&(!v.width||!v.height||source_pitch<row||uint64_t(v.height-1)*source_pitch+row>mapped.size()))||(!bytes&&!mapped.empty()))throw std::invalid_argument("Invalid late readback event");
   const uint64_t payload=128+bytes;if(events_>=1000000||32+payload+32>limit_-std::min(limit_,used_)){Finish(1);return;}
   archive_detail::Writer w(160);w(v.kind,events_+1,v.identity,v.reason,payload,uint64_t(v.source_phase),v.generation,v.width,v.height,v.pitch,v.capacity,v.row_pitch,v.flags,v.slot,v.next,v.requested,v.source_session,v.source_sequence,v.done,v.now,v.before,v.after,v.fences,v.frames);Raw(w.bytes);
   if(bytes)for(uint32_t y=0;y<v.height;++y)Raw(mapped.subspan(size_t(y)*source_pitch,size_t(row)));++events_;
  }catch(...){Finish(2);}
 }
 void Finish(uint32_t reason)noexcept{if(!active_)return;try{archive_detail::Writer w(32);w(uint32_t(0xffffffff),events_,reason,uint32_t(0),uint64_t(0),uint64_t(0));Raw(w.bytes);file_.close();if(!file_)throw std::runtime_error("Late journal close failed");active_=false;Unlock();if(!reason)std::filesystem::rename(root_/"late-readbacks.partial",root_/"late-readbacks.bin");}catch(...){active_=false;file_.close();Unlock();}}
};
} // namespace temp_recomp
