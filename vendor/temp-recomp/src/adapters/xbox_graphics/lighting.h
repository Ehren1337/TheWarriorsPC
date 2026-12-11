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
// Carried forward from runtime/xdk/lighting.h.
#pragma once
#include <algorithm>
#include <cstring>
#include "../../render/native_graphics_backend.h"
#include "../../render/vertex_assembly.h"
namespace xdk {
// Source records remain in the original device for GetLight/GetMaterial.
// Only the native snapshot is decoded; preserve every floating-point bit.
inline gpu::Light ReadLight(const void* source) {
    gpu::Light light;std::memcpy(&light,source,sizeof(light));
    light.type=gpu::LightType(uint32_t(light.type)&3);return light;
}
inline gpu::FixedVertexControls ReadFixedVertexControls(const gpu::State& s) {
    gpu::FixedVertexControls out;
    out.lighting=s.rs[gpu::kRsLighting]!=0;out.specular=s.rs[gpu::kRsSpecularEnable]!=0;
    out.local_viewer=s.rs[gpu::kRsLocalViewer]!=0;out.normalize_normals=s.rs[gpu::kRsNormalizeNormals]!=0;
    if(s.rs[gpu::kRsColorVertex]) {
        out.diffuse=gpu::MaterialSource(s.rs[gpu::kRsDiffuseMaterialSource]&3);
        out.specular_material=gpu::MaterialSource(s.rs[gpu::kRsSpecularMaterialSource]&3);
        out.ambient_material=gpu::MaterialSource(s.rs[gpu::kRsAmbientMaterialSource]&3);
        out.emissive=gpu::MaterialSource(s.rs[gpu::kRsEmissiveMaterialSource]&3);
    }
    out.vertex_blend=s.rs[gpu::kRsVertexBlend];
    uint32_t color=s.rs[gpu::kRsAmbient];out.ambient={float((color>>16)&255)/255.f,float((color>>8)&255)/255.f,float(color&255)/255.f,float(color>>24)/255.f};
    for(unsigned t=0;t<4;++t) {
        const uint32_t tci=s.tss[t][gpu::kTssTexCoordIndex],ttf=s.tss[t][gpu::kTssTextureTransformFlags];
        auto&tc=out.texture[t];tc.set=tci&3;tc.generation=gpu::TextureGeneration((tci>>16)&7);
        tc.transform_components=ttf&7;tc.projected=(ttf&0x100)!=0;
        if(gpu::HasNativeVertexLayout(s)) {
            tc.input_components=gpu::StorageOf(s.vs->native_layout->Description().inputs[9+tc.set].type).components;
            if(!tc.input_components)tc.input_components=2;
        } else if(s.vs&&(s.vs_handle&1)) {
            uint32_t ty=s.vs->inputs[9+tc.set].type;
            tc.input_components=ty==0x16?3:std::min<uint32_t>(ty>>4,4);
            if(ty>>4>4)tc.input_components=3;if(!tc.input_components)tc.input_components=2;
        } else {
            uint32_t code=(s.vs_handle>>(16+tc.set*2))&3;
            tc.input_components=code==0?2:code==1?3:code==2?4:1;
        }
    }
    return out;
}
class NativeFixedVertexSource final:public gpu::FixedVertexSource {
    gpu::FixedVertexControls prepared_;
    bool published_=false;
public:
    explicit NativeFixedVertexSource(bool published=false):published_(published) {}
    const gpu::FixedVertexControls& Capture(const gpu::State& state) override {if(published_)return state.fixed_vertex;prepared_=ReadFixedVertexControls(state);return prepared_;}
};
} // namespace xdk
