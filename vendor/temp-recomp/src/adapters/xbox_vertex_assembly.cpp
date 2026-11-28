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
// Legacy vertex reads and assembly entry points from the bundled runtime.
#include "xbox_vertex_assembly.h"
#include "../render/vertex_assembly.h"
#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"

namespace temp_recomp {

const uint8_t* XboxVertexBytes(uint32_t resource, uint32_t offset) {
    constexpr uint32_t kResourceData = 4;
    const uint32_t data = mem::VirtualFromPhysical(kernel::R32(resource + kResourceData));
    return static_cast<const uint8_t*>(kernel::HostPtr(data + offset));
}

} // namespace temp_recomp

namespace gpu {

bool AssembleNativeIndexed(const State& state, const VertexLayout& layout, uint32_t prim,
                           const PreparedIndexRange16& range, Assembled& out,
                           Backend* uploads, const VertexBuffer* host0) {
    return AssembleNativeIndexed(temp_recomp::XboxVertexBytes, state, layout, prim, range, out, uploads, host0);
}

bool AssembleNativeLayout(const State& state, const VertexLayout& layout, uint32_t prim,
                          uint32_t start, uint32_t count, const uint8_t* indices,
                          Assembled& out, const VertexBuffer* host0) {
    return AssembleNativeLayout(temp_recomp::XboxVertexBytes, state, layout, prim, start, count, indices, out, host0);
}

bool Assemble(const State& state, uint32_t prim, uint32_t start, uint32_t count,
              const uint8_t* indices, Assembled& out, const VertexBuffer* host0) {
    return Assemble(temp_recomp::XboxVertexBytes, state, prim, start, count, indices, out, host0);
}

bool AssembleNativeLayoutToUpload(const State& state, const VertexLayout& layout, uint32_t prim,
                                  uint32_t start, uint32_t count, const uint8_t* indices,
                                  Assembled& out, Backend& uploads, const VertexBuffer* host0) {
    return AssembleNativeLayoutToUpload(temp_recomp::XboxVertexBytes, state, layout, prim, start, count, indices, out, uploads, host0);
}

bool AssembleToUpload(const State& state, uint32_t prim, uint32_t start, uint32_t count,
                      const uint8_t* indices, Assembled& out, Backend& uploads,
                      const VertexBuffer* host0) {
    return AssembleToUpload(temp_recomp::XboxVertexBytes, state, prim, start, count, indices, out, uploads, host0);
}

} // namespace gpu
