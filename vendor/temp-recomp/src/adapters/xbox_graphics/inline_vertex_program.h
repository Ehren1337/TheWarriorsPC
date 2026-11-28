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
// Carried forward from runtime/xdk/inline_vertex_program.h.
#pragma once
#include <cstdint>
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include "../../render/xbox_vertex_instructions.h"
#include <stdexcept>
namespace xdk {
// Source upload cursor only. Instructions become immutable native semantics;
// this adapter owns neither a GPU emulator nor a duplicate instruction bank.
class InlineVertexProgramUpload {
 uint32_t next_=0;bool positioned_=false;
public:
 void Reset(){next_=0;positioned_=false;}
 void Seek(uint32_t slot){if(slot>=136)throw std::out_of_range("Inline vertex-program position exceeds136 slots");next_=slot;positioned_=true;}
 uint32_t Plan(uint32_t head,uint32_t words)const{
  if(!positioned_||head!=(words<<18|0xb00)||!words||words>32||(words&3)||next_>136||words/4>136-next_)
   throw std::invalid_argument("Unsupported inline vertex-program upload extent/packet");
  return next_;
 }
 void Commit(uint32_t words){next_+=words/4;}
 uint32_t Next()const{return next_;}
};

// Copied source fragments plus immutable native semantics;not a mutable device
// program bank. Caller serializes access and supplies one deterministic decoder.
class InlineVertexProgramCache {
 struct Entry{std::array<uint32_t,32>words{};std::shared_ptr<const gpu::VertexProgram>program;uint64_t hash=0,age=0;size_t count=0;};
 std::array<Entry,64>entries_{};uint64_t age_=0;
public:
 static constexpr size_t Capacity=64;
 static bool Enabled(){static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_INLINE_PROGRAM_CACHE");if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;throw std::invalid_argument("TEMP_RECOMP_INLINE_PROGRAM_CACHE must be0 or1");}();return enabled;}
 static uint64_t Hash(std::span<const uint32_t>words){uint64_t h=1469598103934665603ull^words.size();for(auto w:words)h=(h^w)*1099511628211ull;h^=h>>33;h*=0xff51afd7ed558ccdull;return h^(h>>33);}
 void Reset(){for(auto&e:entries_)e={};age_=0;}
 template<class Factory>std::pair<std::shared_ptr<const gpu::VertexProgram>,bool>Get(std::span<const uint32_t>words,uint64_t hash,Factory&&factory){
  if(words.empty()||words.size()>32||(words.size()&3))throw std::invalid_argument("Invalid cached vertex fragment extent");
  if(age_==UINT64_MAX)Reset();
  const auto first=size_t(hash%16)*4;Entry*replace=&entries_[first];
  for(size_t n=first;n<first+4;++n){auto&e=entries_[n];
   if(e.program&&e.hash==hash&&e.count==words.size()&&std::equal(words.begin(),words.end(),e.words.begin())){e.age=++age_;return {e.program,true};}
   if(!e.program||(replace->program&&e.age<replace->age))replace=&e;
  }
  auto program=factory(words);if(!program||program->Size()!=words.size()/4)throw std::logic_error("Invalid owned vertex fragment from decoder");
  std::copy(words.begin(),words.end(),replace->words.begin());replace->count=words.size();replace->hash=hash;replace->age=++age_;replace->program=std::move(program);return {replace->program,false};
 }
};

} // namespace xdk
