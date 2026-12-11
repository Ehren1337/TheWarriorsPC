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
// Carried forward from runtime/xdk/viewport_origin_3925.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace xdk {
// 3925 emits a screen origin in NV097_SET_VIEWPORT_OFFSET even for its
// fixed-function program. The CPU projection table does not contain that
// origin. Retain the emitted values, not a presumed library bias constant.
class ViewportOrigin3925 {
 std::array<float,2> offset_{};unsigned mask_=0;
public:
 void Reset(){*this={};}
 static bool Method(uint32_t method){return method==0xa20||method==0xa24;}
 void Write(uint32_t method,uint32_t bits){
  if(!Method(method))throw std::invalid_argument("Unknown older viewport origin method");
  const float value=std::bit_cast<float>(bits);
  if(!std::isfinite(value))throw std::invalid_argument("Nonfinite older viewport origin");
  const unsigned axis=(method-0xa20)/4;offset_[axis]=value;mask_|=1u<<axis;
 }
 std::array<float,2> Fixed(const gpu::Viewport&viewport)const{
  if(mask_!=3)return {};
  // Native viewport placement already includes X/Y.
  return {offset_[0]-float(viewport.x),offset_[1]-float(viewport.y)};
 }
};
// The library's viewport record counts pixels of the picture. Its supersampled
// targets are larger surfaces without hardware samples: every command it emits
// is scaled, and so is the native viewport.
inline gpu::Viewport TargetViewport3925(const std::array<uint32_t,6>&record,float super_x,float super_y){
 if(!super_x&&!super_y)super_x=super_y=1; // Not yet set by the first SetRenderTarget.
 if(!(super_x>0&&super_x<=8&&super_y>0&&super_y<=8))
  throw std::invalid_argument("Invalid older viewport source sampling scale");
 const auto scaled=[](uint32_t pixels,float scale){return uint32_t(double(pixels)*scale+.5);};
 return {scaled(record[0],super_x),scaled(record[1],super_y),scaled(record[2],super_x),scaled(record[3],super_y),
         std::bit_cast<float>(record[4]),std::bit_cast<float>(record[5])};
}
}
