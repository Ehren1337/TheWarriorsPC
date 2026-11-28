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
// Carried forward from runtime/xdk/vertex_layout_source.h.
#pragma once
#include "../../render/native_graphics_state.h"
namespace xdk {
constexpr bool DecodeVertexFormat(uint32_t source,gpu::VertexFormat& format){
    using F=gpu::VertexFormat;
    switch(source){
        case 0:case 0x02:format=F::None;return true;
        case 0x12:format=F::Float1;return true;case 0x22:format=F::Float2;return true;
        case 0x32:format=F::Float3;return true;case 0x42:format=F::Float4;return true;
        case 0x72:format=F::FloatXYW;return true;case 0x40:format=F::Bgra8Unorm;return true;
        case 0x11:format=F::Snorm16x1;return true;case 0x21:format=F::Snorm16x2;return true;
        case 0x31:format=F::Snorm16x3;return true;case 0x41:format=F::Snorm16x4;return true;
        case 0x14:format=F::Unorm8x1;return true;case 0x24:format=F::Unorm8x2;return true;
        case 0x34:format=F::Unorm8x3;return true;case 0x44:format=F::Unorm8x4;return true;
        case 0x15:format=F::Sint16x1;return true;case 0x25:format=F::Sint16x2;return true;
        case 0x35:format=F::Sint16x3;return true;case 0x45:format=F::Sint16x4;return true;
        case 0x16:format=F::Snorm111110;return true;default:return false;
    }
}
// Capture once, before publication. Unknown source formats keep the full old path.
inline bool CaptureVertexLayout(gpu::VertexShader& shader,bool requested,bool supported){
    if(!requested||!supported||shader.native_layout)return false;
    gpu::VertexLayoutDescription layout;layout.stream_stride=shader.stream_stride;
    for(size_t i=0;i<layout.inputs.size();++i){
        const auto& in=shader.inputs[i];if(in.stream<0)continue;
        gpu::VertexFormat type;if(in.stream>15||!DecodeVertexFormat(in.type,type))return false;
        layout.inputs[i]={in.stream,in.offset,type};
    }
    shader.native_layout=gpu::CreateVertexLayout(layout);return true;
}
} // namespace xdk
