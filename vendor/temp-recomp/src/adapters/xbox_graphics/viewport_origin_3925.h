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
 std::array<float,2> Fixed(const gpu::Viewport&viewport,float super_x,float super_y)const{
  if(mask_!=3)return {};
  if(!std::isfinite(super_x)||!std::isfinite(super_y)||super_x<=0||super_y<=0)
   throw std::invalid_argument("Invalid older viewport source sampling scale");
  // Native viewport placement already includes X/Y. Source supersampling is
  // separate from the native backend's chosen rendering resolution.
  return {offset_[0]/super_x-float(viewport.x),offset_[1]/super_y-float(viewport.y)};
 }
};
}
