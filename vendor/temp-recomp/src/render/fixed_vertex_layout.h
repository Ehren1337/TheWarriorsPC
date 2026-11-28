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
// Carried forward from the project's bundled runtime/gpu/fixed_vertex_layout.h.
// Native interleaved fixed-pipeline inputs. No source formats, handles or commands.
#pragma once
#include "vertex_layout.h"
namespace gpu {
enum class FixedPosition:uint8_t {None,XYZ,XYZW};
struct FixedVertexInputs {
    FixedPosition position=FixedPosition::None;
    uint8_t weights=0;
    bool normal=false,point_size=false,diffuse=false,specular=false;
    std::array<uint8_t,4> texture_components{};
    bool pretransformed=false;
};
inline VertexLayoutDescription FixedVertexLayout(const FixedVertexInputs& inputs) {
    if(inputs.position>FixedPosition::XYZW||inputs.weights>4||
       (inputs.pretransformed&&inputs.position!=FixedPosition::XYZW))
        throw std::invalid_argument("Invalid fixed vertex inputs");
    VertexLayoutDescription layout;layout.pretransformed=inputs.pretransformed;
    auto add=[&](unsigned slot,VertexFormat format){
        layout.inputs[slot]={0,layout.stream_stride[0],format};
        layout.stream_stride[0]+=StorageOf(format).bytes;
    };
    auto floats=[](unsigned n){return VertexFormat(unsigned(VertexFormat::Float1)+n-1);};
    if(inputs.position!=FixedPosition::None)add(0,inputs.position==FixedPosition::XYZ?VertexFormat::Float3:VertexFormat::Float4);
    if(inputs.weights)add(1,floats(inputs.weights));
    if(inputs.normal)add(2,VertexFormat::Float3);
    if(inputs.point_size)add(6,VertexFormat::Float1);
    if(inputs.diffuse)add(3,VertexFormat::Bgra8Unorm);
    if(inputs.specular)add(4,VertexFormat::Bgra8Unorm);
    for(unsigned i=0;i<4;++i){
        const unsigned n=inputs.texture_components[i];
        if(n>4)throw std::invalid_argument("Invalid fixed texture-coordinate width");
        if(n)add(9+i,floats(n));
    }
    return layout;
}
}
