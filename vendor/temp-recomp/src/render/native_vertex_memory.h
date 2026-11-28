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
// Carried forward from the projectâ€™s bundled runtime/gpu/vertex_memory.h.
// Native borrowed vertex bytes; no source resource headers or format words.
#pragma once
#include <cstdint>
#include <stdexcept>
namespace gpu {
// An optional address window rebases an attribute offset modulo its byte size.
// Vertex stride remains linear from that rebased attribute start. Owner keeps
// both descriptor and bytes immutable/readable through draw consumption/fences.
struct VertexMemoryWindow {
    const uint8_t* base=nullptr;uint64_t bytes=0;
    bool Contains(const uint8_t* p)const noexcept {
        const auto lo=reinterpret_cast<uintptr_t>(base),at=reinterpret_cast<uintptr_t>(p);
        return base&&bytes&&at>=lo&&uint64_t(at-lo)<bytes;
    }
    bool LinearAttribute(const uint8_t* p,uint32_t offset)const noexcept {
        return Contains(p)&&uint64_t(offset)<bytes-(reinterpret_cast<uintptr_t>(p)-reinterpret_cast<uintptr_t>(base));
    }
    const uint8_t* Attribute(const uint8_t* p,uint32_t offset)const {
        if(!Contains(p))throw std::invalid_argument("Invalid native vertex address window");
        const uint64_t at=reinterpret_cast<uintptr_t>(p)-reinterpret_cast<uintptr_t>(base),delta=uint64_t(offset)<bytes?uint64_t(offset):uint64_t(offset)%bytes;
        const uint64_t rebased=delta>=bytes-at?delta-(bytes-at):at+delta;
        return base+rebased;
    }
};
struct VertexStream {
    uint32_t vb=0,stride=0; // Source boundary only; data overrides opaque resource.
    const uint8_t* data=nullptr;
    const VertexMemoryWindow* window=nullptr;
};
// Resolves an opaque source buffer and its attribute byte offset. Host streams
// supply data directly and never invoke the resolver.
using VertexMemoryResolver = const uint8_t* (*)(uint32_t resource, uint32_t offset);

class VertexStreamSource {
public:
    virtual ~VertexStreamSource()=default;
    virtual VertexStream Capture(uint32_t resource,uint32_t stride)=0;
};
} // namespace gpu
