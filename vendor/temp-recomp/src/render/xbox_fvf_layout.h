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
// Carried forward from the project's bundled runtime/xdk/fvf_layout_source.h.
// Source FVF bits end at this adapter; the assembler receives typed native inputs.
#pragma once
#include "fixed_vertex_layout.h"
#include "vertex_layout_policy.h"
#include <cstdlib>
namespace xdk {
inline bool NativeFvfLayoutsEnabled(){
    static const bool enabled=gpu::UseNativeVertexLayouts(std::getenv("TEMP_RECOMP_NATIVE_VERTEX_LAYOUTS"));
    return enabled;
}
inline gpu::VertexLayoutDescription FvfVertexLayout(uint32_t source) {
    gpu::FixedVertexInputs inputs;
    const unsigned position=source&0xE;
    if(position==2)inputs.position=gpu::FixedPosition::XYZ;
    else if(position==4){inputs.position=gpu::FixedPosition::XYZW;inputs.pretransformed=true;}
    else if(position>=6&&position<=12){inputs.position=gpu::FixedPosition::XYZ;inputs.weights=uint8_t((position-4)/2);}
    inputs.normal=(source&0x10)!=0;inputs.point_size=(source&0x20)!=0;
    inputs.diffuse=(source&0x40)!=0;inputs.specular=(source&0x80)!=0;
    constexpr uint8_t widths[]={2,3,4,1};
    const unsigned textures=(source>>8)&15;
    for(unsigned i=0;i<textures&&i<4;++i)inputs.texture_components[i]=widths[(source>>(16+i*2))&3];
    return gpu::FixedVertexLayout(inputs);
}
// Serialized by the source device lock. Only complete immutable bindings escape;
// queued draws retain their own shared owner after bounded cache eviction.
class FvfLayoutBindings {
    struct Entry {uint32_t source=0;std::shared_ptr<gpu::VertexShader> binding;};
    std::array<Entry,16> entries_{};
    size_t next_=0;
public:
    std::shared_ptr<gpu::VertexShader> Capture(uint32_t source,std::shared_ptr<const gpu::VertexProgram>program={}) {
        if(source&1)throw std::invalid_argument("Shader handle is not a fixed vertex format");
        for(const auto&e:entries_)if(e.binding&&e.source==source&&e.binding->native_program==program)return e.binding;
        auto binding=std::make_shared<gpu::VertexShader>();
        binding->native_layout=gpu::CreateVertexLayout(FvfVertexLayout(source));
        binding->native_program=std::move(program);if(binding->native_program)binding->program_type=0x2078;
        // Preserve source readback in State::vs_handle; no synthetic guest handle.
        auto&e=entries_[next_];e.source=source;e.binding=binding;
        next_=(next_+1)%entries_.size();
        return binding;
    }
};
}
