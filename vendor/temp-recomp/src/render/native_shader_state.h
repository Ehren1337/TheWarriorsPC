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
// Carried forward from the project's bundled runtime/gpu/shaders.h.
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#include "native_graphics_state.h"
#include "xbox_vertex_instructions.h"
#include "xbox_shader_hash.h"
#include "xbox_shader_hooks.h"
#include "xbox_pixel_shader_hlsl.h"
#include "xbox_fixed_vertex_hlsl.h"
#include "xbox_draw_constants.h"

// HLSL for the title's shaders and for its fixed function state, per the XDK's definitions of both
namespace gpu {

// Full encoded image content only;separate from persisted shader/cache keys.

inline const FixedPixelProgram* NativeFixedPixelProgram(const State& s){
    if(s.fixed_pixel)return s.fixed_pixel.get();
    static const FixedPixelProgram passthrough(FixedPixelDescription{});
    return &passthrough;
}
PixelKey MakePixelKey(const State& s,const TexInfo tex[4],const PixelControls& controls);
inline PixelKey MakePixelKey(const State&s,const TexInfo tex[4]){return MakePixelKey(s,tex,s.pixel_controls);}

// vertex program microcode to HLSL, regs is the bit mask of v registers the draw supplies
// decode: VertexDecode per register, 4 bits each, for elements the input assembler hands over raw
std::string VertexProgramHlsl(const std::vector<uint32_t>& program, uint16_t regs, uint64_t decode = 0);
// The semantic-input overload is declared in gpu/vertex_instructions.h.
FixedKey MakeFixedKey(const State& s,const FixedVertexControls& controls);
inline FixedKey MakeFixedKey(const State& s){return MakeFixedKey(s,s.fixed_vertex);}
}  // namespace gpu
