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
// Carried forward from the projectâ€™s bundled runtime/gpu/memory_region.h.
#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
namespace gpu {
// Logical source allocation views. Host resource layout/compression belongs to
// the PC driver; a region update transfers ownership after prior GPU work.
struct MemoryRegion {
 uint32_t identity=0,bytes=0,row_pitch=0;
 bool operator==(const MemoryRegion&)const=default;
};
class MemoryRegionBindings {
 std::array<MemoryRegion,64> regions_{};
 uint64_t revision_=0;
public:
 static void Validate(uint32_t slot,const MemoryRegion&r){
  if(slot>=64||(!r.bytes&&(r.identity||r.row_pitch))||
     (r.bytes&&(!r.row_pitch||r.row_pitch>r.bytes||uint64_t(r.identity)+r.bytes>0x100000000ull)))
   throw std::invalid_argument("Invalid native allocation region");
 }
 void Publish(uint32_t slot,const MemoryRegion&r){Validate(slot,r);regions_[slot]=r;++revision_;}
 const MemoryRegion&At(uint32_t slot)const{if(slot>=64)throw std::out_of_range("Native allocation slot");return regions_[slot];}
 uint64_t Revision()const{return revision_;}
};
}
