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
// Carried forward from runtime/xdk/indexed_primitive_run.h, added in 4a770d5.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
namespace temp_recomp {
// Structural source recognition only. A caller must hold the existing source
// lock/backing lease and prove no deferred write overlaps each inspected span.
// Recognition never executes a command, publishes a result or changes memory.
struct IndexedPrimitiveRun {
 struct Packet{uint32_t head=0,source=0,words=0;};
 static constexpr unsigned MaximumPackets=32;
 uint32_t primitive=0,end=0,attribute_words=0;unsigned packets=0;
 std::array<Packet,MaximumPackets>indices{};
};
template<class Available,class Read>
std::optional<IndexedPrimitiveRun>RecognizeIndexedPrimitiveRun(uint32_t at,uint32_t end,Available&&available,Read&&read){
 if((at&3)||end<at||uint64_t(at)+8>end||!available(at,8))return {};
 if(read(at)!=0x417fcu)return {};IndexedPrimitiveRun result;result.primitive=read(at+4);
 if(!result.primitive||result.primitive>10)return {};
 uint32_t p=at+8;
 for(unsigned count=0;count<=IndexedPrimitiveRun::MaximumPackets;++count){
  if(uint64_t(p)+4>end||!available(p,4))return {};const uint32_t head=read(p);
  if(head==0x417fcu){
   if(!count||uint64_t(p)+8>end||!available(p+4,4)||read(p+4)!=0)return {};
   result.end=p+8;return result;
  }
  if(count==IndexedPrimitiveRun::MaximumPackets)return {};
  const uint32_t method=head&0x1ffcu,words=(head>>18)&0x7ffu;
  if((method!=0x1800u&&method!=0x1808u)||!words||
     (head!=(words<<18|method)&&head!=(words<<18|method|0x40000000u))||(!(head&0x40000000u)&&words!=1))return {};
  const uint64_t next=uint64_t(p)+4+uint64_t(words)*4;
  if(next>end||next>UINT32_MAX||!available(p+4,words*4))return {};
  result.indices[count]={head,p+4,words};++result.packets;result.attribute_words+=words;p=uint32_t(next);
 }
 return {};
}
} // namespace temp_recomp
