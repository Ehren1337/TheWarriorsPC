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
// Carried forward from the project's bundled runtime/gpu/native_input_definitions.h.
// Native immutable shader definitions for developer-only input capture.
#pragma once
#include "consumer_input_capture.h"
namespace temp_recomp {
inline std::vector<uint8_t>EncodeNativeInputPrograms(const gpu::State&s){
 if(!s.vs||!s.vs->native_layout||(s.ps&&!s.ps->native_combiner))throw std::invalid_argument("Input capture requires native shader bindings");
 archive_detail::Writer w(1u<<20);w(uint32_t(1),s.vs->native_layout->Description(),bool(s.vs->native_program));
 if(s.vs->native_program){const auto n=s.vs->native_program->Size();if(n>4096)throw std::length_error("Input shader instruction cap");w.Count(n);for(size_t i=0;i<n;++i)w(s.vs->native_program->Read(i));}
 w(bool(s.ps));if(s.ps)w(s.ps->native_combiner->Description());w(bool(s.fixed_pixel));if(s.fixed_pixel)w(s.fixed_pixel->Description());return std::move(w.bytes);
}
inline gpu::State DecodeNativeInputPrograms(std::span<const uint8_t>bytes){
 if(bytes.size()>(1u<<20))throw std::length_error("Input shader byte cap");archive_detail::Reader r(bytes,1u<<20);uint32_t version;r(version);if(version!=1)throw std::invalid_argument("Input shader schema");
 gpu::State s;s.vs=std::make_shared<gpu::VertexShader>();gpu::VertexLayoutDescription layout;r(layout);s.vs->native_layout=gpu::CreateVertexLayout(layout);bool present;r(present);
 if(present){const auto n=r.Count(4096);r.Allocate(size_t(n)*sizeof(gpu::VertexInstruction));std::vector<gpu::VertexInstruction>code(n);for(auto&i:code)r(i);s.vs->native_program=gpu::CreateNativeVertexProgram(code);}
 r(present);if(present){gpu::PixelCombinerDescription d;r(d);s.ps=std::make_shared<gpu::PixelShader>();s.ps->native_combiner=gpu::CreateNativePixelCombiner(d);}
 r(present);if(present){gpu::FixedPixelDescription d;r(d);s.fixed_pixel=gpu::CreateFixedPixelProgram(d);}if(r.Remaining())throw std::invalid_argument("Trailing input shader bytes");return s;
}
inline void ConsumedNativePrograms(const gpu::State&s)noexcept{
 if(!ObservingConsumerInput())return;auto&scope=*consumer_input_scope;
 try{const auto bytes=EncodeNativeInputPrograms(s);scope.sink->Note(scope.ticket,4,{1,0,0,0},bytes);}catch(...){scope.sink->Finish(2);}
}
} // namespace temp_recomp
