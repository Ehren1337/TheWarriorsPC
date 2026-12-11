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
// Carried forward from the project's bundled runtime/gpu/vertex.h.
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#include <memory>
#include <algorithm>
#include <stdexcept>

#include "native_graphics_state.h"
#include "native_geometry/input.h"

namespace xdk {class InlineIndexBatch;}
namespace gpu {
class Backend;

// the FVF bits translated to the register layout the XDK's declarations use
void FvfInputs(uint32_t fvf, VertexShader& out);

// Declared raw-input hint only: no stream/resource reads. Actual drawing still
// computes its own layout; a mismatch simply misses optional shader preparation.
bool ShaderInputHint(const VertexLayout&, uint16_t& regs, uint64_t& decode);
// Raw element encoding used by immutable GPU geometry. No guest-data read.
bool NativeRawVertexElement(VertexFormat, uint8_t& format, uint8_t& decode, uint32_t& bytes);

// Decode one bounded native attribute using the same conversion as assembly.
std::array<float,4> DecodeVertexAttribute(VertexFormat, std::span<const uint8_t>);

// Synchronous borrowed planning input. Keep these aligned uint16_t values alive
// and unchanged through planning/assembly. This object supplies no queued lifetime.
// Direct bounds are restricted to the batch that owns and emits the indices.
class PreparedIndexRange16 {
    std::span<const uint16_t> values_;
    uint16_t minimum_=UINT16_MAX,maximum_=0;

    friend class xdk::InlineIndexBatch;
    PreparedIndexRange16(std::span<const uint16_t> values, uint16_t maximum)
        : values_(values), minimum_(0), maximum_(maximum) {}

public:
    explicit PreparedIndexRange16(std::span<const uint16_t> values):values_(values){
        if(values.size()>UINT32_MAX)throw std::length_error("Native index range count overflow");
        // Separate unsigned reductions let native code scan full rows at once.
        uint16_t low = UINT16_MAX, high = 0;
        for (const auto index : values) {
            low = std::min(low, index);
            high = std::max(high, index);
        }
        minimum_ = low;
        maximum_ = high;
    }
    uint16_t Minimum()const{return minimum_;}uint16_t Maximum()const{return maximum_;}
    uint32_t Count()const{return uint32_t(values_.size());}
    const uint8_t*Data()const{return reinterpret_cast<const uint8_t*>(values_.data());}
};
// Reuse the same checked source range during synchronous native assembly.
// Observation mode retains its original per-index scan/read events.
bool AssembleNativeIndexed(const State&,const VertexLayout&,uint32_t prim,const PreparedIndexRange16&,
                           Assembled&,Backend*uploads=nullptr,const VertexBuffer*host_stream0=nullptr);

// Decode a checked native input plan without allocating a derived shader/layout.
// The description is consumed synchronously; Assembled carries its own draw metadata.
bool AssembleNativeLayout(const State&,const VertexLayout&,uint32_t prim,uint32_t start,uint32_t count,
                          const uint8_t*indices,Assembled&,const VertexBuffer*host_stream0=nullptr);

// false when there is nothing to draw
// indices: the title's 16 bit indices, null for an unindexed draw
bool Assemble(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, Assembled& out,
              const VertexBuffer* host_stream0 = nullptr);

// Fill only the shader-relevant fields of a fresh Assembled value. The real
// draw still assembles and validates its own vertex data.
bool DescribeQueuedShaderInputs(const State&, uint32_t prim, uint32_t count,
                                const VertexBuffer* host_stream0, Assembled& out) noexcept;

// Pure classification of the current layout/FP/stream metadata;no payload reads.
bool UsesNativeGeometryUpload(const State&,const VertexLayoutDescription&);
// Direct producer upload is explicit; ordinary CPU-only assembly stays usable.
bool AssembleToUpload(const State&,uint32_t,uint32_t,uint32_t,const uint8_t*,Assembled&,Backend&,const VertexBuffer* = nullptr);
bool AssembleNativeLayoutToUpload(const State&,const VertexLayout&,uint32_t,uint32_t,uint32_t,const uint8_t*,Assembled&,Backend&,const VertexBuffer* = nullptr);

// SDK entry points accept an optional source resolver explicitly. Pass nullptr
// when all referenced streams supply host data.
bool AssembleNativeIndexed(VertexMemoryResolver, const State&, const VertexLayout&, uint32_t prim,
                           const PreparedIndexRange16&, Assembled&, Backend*, const VertexBuffer*);
bool AssembleNativeLayout(VertexMemoryResolver, const State&, const VertexLayout&,
                          uint32_t prim, uint32_t start, uint32_t count,
                          const uint8_t* indices, Assembled&, const VertexBuffer*);
bool Assemble(VertexMemoryResolver, const State&, uint32_t prim, uint32_t start, uint32_t count,
              const uint8_t* indices, Assembled&, const VertexBuffer*);
bool AssembleNativeLayoutToUpload(VertexMemoryResolver, const State&, const VertexLayout&,
                                  uint32_t prim, uint32_t start, uint32_t count,
                                  const uint8_t* indices, Assembled&, Backend&, const VertexBuffer*);
bool AssembleToUpload(VertexMemoryResolver, const State&, uint32_t prim, uint32_t start, uint32_t count,
                      const uint8_t* indices, Assembled&, Backend&, const VertexBuffer*);

}  // namespace gpu
