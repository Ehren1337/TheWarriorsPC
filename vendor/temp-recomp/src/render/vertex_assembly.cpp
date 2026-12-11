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
// Carried forward from the project's bundled runtime/gpu/vertex.cpp.
#include "native_graphics_backend.h"
#include "native_geometry/resource.h"
#include "native_geometry/unit_coordinates.h"
#include "vertex_assembly.h"
#include "vertex_input_census.h"
#include "vertex_conversion.h"
#include "native_strip_indices.h"
#include "native_vertex_fetch.h"
#include <xmmintrin.h>
#ifndef TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#define TEMP_RECOMP_PRODUCER_INPUT_CAPTURE 0
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "consumer_input_capture.h"
#endif

#include "xbox_fvf_layout.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <type_traits>

#include <dxgiformat.h>

#include "../runtime/core/log.h"
#include "../profiling/native_trace.h"

namespace gpu {

namespace {

constexpr uint32_t kTypeFloat2H = 0x72;  // FLOAT2H
// D3DVSDT_NONE: a FLOAT with no components, the register reads no stream data
constexpr uint32_t kTypeNone = 0x02;

// D3DVSDT: low nibble the kind, high nibble the component count
void Convert(uint32_t type, const uint8_t* p, float* o) {
    o[0] = 0;
    o[1] = 0;
    o[2] = 0;
    o[3] = 1;
    uint32_t kind = type & 15;
    uint32_t n = std::min<uint32_t>((type >> 4) & 15, 4);
    if (type == kTypeFloat2H) {
        float v[3];
        std::memcpy(v, p, 12);
        o[0] = v[0];
        o[1] = v[1];
        o[3] = v[2];
        return;
    }
    switch (kind) {
        case 0:  // D3DCOLOR, bytes B G R A
            o[0] = p[2] / 255.0f;
            o[1] = p[1] / 255.0f;
            o[2] = p[0] / 255.0f;
            o[3] = p[3] / 255.0f;
            break;
        case 1:  // NORMSHORT
            for (uint32_t i = 0; i < n; i++) {
                int16_t s;
                std::memcpy(&s, p + i * 2, 2);
                o[i] = std::max(s / 32767.0f, -1.0f);
            }
            break;
        case 2:  // FLOAT
            std::memcpy(o, p, n * 4);
            break;
        case 4:  // PBYTE
            for (uint32_t i = 0; i < n; i++) o[i] = p[i] / 255.0f;
            break;
        case 5:  // SHORT
            for (uint32_t i = 0; i < n; i++) {
                int16_t s;
                std::memcpy(&s, p + i * 2, 2);
                o[i] = s;
            }
            break;
        case 6: {  // NORMPACKED3, 11 11 10 signed
            uint32_t v;
            std::memcpy(&v, p, 4);
            int32_t x = int32_t(v << 21) >> 21;
            int32_t y = int32_t(v << 10) >> 21;
            int32_t z = int32_t(v) >> 22;
            o[0] = std::max(x / 1023.0f, -1.0f);
            o[1] = std::max(y / 1023.0f, -1.0f);
            o[2] = std::max(z / 511.0f, -1.0f);
            break;
        }
        default:
            break;
    }
}

void Convert(VertexFormat type, const uint8_t* data, float* output) {
    ConvertVertexAttribute(type, data, output);
}

// A/B switch: 0 converts every vertex on the CPU, the older path
#ifndef XBE_RAW_VERTICES
#define XBE_RAW_VERTICES 1
#endif
constexpr bool kRawVertices = XBE_RAW_VERTICES;

// D3DVSDT type as the input assembler reads it: DXGI format, what the vertex shader does after, bytes the format reads
struct HostElement {
    uint8_t format = 0;
    uint8_t decode = kDecodeNone;
    uint8_t bytes = 0;
};
HostElement HostFormat(uint32_t type) {
    switch (type) {
        case 0x12: return {DXGI_FORMAT_R32_FLOAT, kDecodeNone, 4};
        case 0x22: return {DXGI_FORMAT_R32G32_FLOAT, kDecodeNone, 8};
        case 0x32: return {DXGI_FORMAT_R32G32B32_FLOAT, kDecodeNone, 12};
        case 0x42: return {DXGI_FORMAT_R32G32B32A32_FLOAT, kDecodeNone, 16};
        case kTypeFloat2H: return {DXGI_FORMAT_R32G32B32_FLOAT, kDecodeFloat2H, 12};
        case 0x40: return {DXGI_FORMAT_B8G8R8A8_UNORM, kDecodeNone, 4};  // D3DCOLOR, bytes B G R A
        case 0x11: return {DXGI_FORMAT_R16_SNORM, kDecodeNone, 2};
        case 0x21: return {DXGI_FORMAT_R16G16_SNORM, kDecodeNone, 4};
        case 0x31: return {DXGI_FORMAT_R16G16B16A16_SNORM, kDecodeW1, 8};
        case 0x41: return {DXGI_FORMAT_R16G16B16A16_SNORM, kDecodeNone, 8};
        case 0x14: return {DXGI_FORMAT_R8_UNORM, kDecodeNone, 1};
        case 0x24: return {DXGI_FORMAT_R8G8_UNORM, kDecodeNone, 2};
        case 0x34: return {DXGI_FORMAT_R8G8B8A8_UNORM, kDecodeW1, 4};
        case 0x44: return {DXGI_FORMAT_R8G8B8A8_UNORM, kDecodeNone, 4};
        case 0x15: return {DXGI_FORMAT_R16_SINT, kDecodeInt, 2};
        case 0x25: return {DXGI_FORMAT_R16G16_SINT, kDecodeInt, 4};
        case 0x35: return {DXGI_FORMAT_R16G16B16A16_SINT, kDecodeIntW1, 8};
        case 0x45: return {DXGI_FORMAT_R16G16B16A16_SINT, kDecodeInt, 8};
        case 0x16: return {DXGI_FORMAT_R32_UINT, kDecodePacked, 4};
        default: return {};
    }
}

// the index list for a primitive the input assembler has no topology for, or for converted vertices
template <typename F>
void ListIndices(uint32_t prim, uint32_t count, F local, std::vector<uint32_t>& ix, Topology& topology) {
    TEMP_XBE_ZONE("Native primitive index build");
    // Reserve the emitted list, not three times the input for every topology.
    // Keep the source callback's original left-to-right read order.
    size_t emitted=0;
    switch(prim){
        case 1:emitted=count;break;
        case 2:emitted=size_t(count/2)*2;break;
        case 3:emitted=count>1?size_t(count-1)*2:0;if(count>2)emitted+=2;break;
        case 4:emitted=count>1?size_t(count-1)*2:0;break;
        case 5:emitted=size_t(count/3)*3;break;
        case 6:case 7:case 10:emitted=count>2?size_t(count-2)*3:0;break;
        case 8:emitted=size_t(count/4)*6;break;
        case 9:emitted=count>3?size_t((count-2)/2)*6:0;break;
    }
    if(emitted>ix.max_size()-ix.size())throw std::length_error("Primitive index list exceeds storage");
    ix.reserve(ix.size()+emitted);
    topology = Topology::Triangles;
    switch (prim) {
        case 1:
            topology = Topology::Points;
            for(uint32_t i=0;i<count;++i)ix.push_back(local(i));
            break;
        case 2:
            topology = Topology::Lines;
            for(uint32_t i=0;i+1<count;i+=2){ix.push_back(local(i));ix.push_back(local(i+1));}
            break;
        case 3:
        case 4:
            topology = Topology::Lines;
            for(uint32_t i=0;i+1<count;++i){ix.push_back(local(i));ix.push_back(local(i+1));}
            if(prim==3&&count>2){ix.push_back(local(count-1));ix.push_back(local(0));}
            break;
        case 5:
            for(uint32_t i=0;i+2<count;i+=3){ix.push_back(local(i));ix.push_back(local(i+1));ix.push_back(local(i+2));}
            break;
        case 6:
            for(uint32_t i=0;i+2<count;++i){
                if(i&1){ix.push_back(local(i+1));ix.push_back(local(i));}
                else{ix.push_back(local(i));ix.push_back(local(i+1));}
                ix.push_back(local(i+2));
            }
            break;
        case 7:
        case 10:
            for(uint32_t i=1;i+1<count;++i){ix.push_back(local(0));ix.push_back(local(i));ix.push_back(local(i+1));}
            break;
        case 8:
            for(uint32_t i=0;i+3<count;i+=4){
                ix.push_back(local(i));ix.push_back(local(i+1));ix.push_back(local(i+2));
                ix.push_back(local(i));ix.push_back(local(i+2));ix.push_back(local(i+3));
            }
            break;
        case 9:
            for(uint32_t i=0;i+3<count;i+=2){
                ix.push_back(local(i));ix.push_back(local(i+1));ix.push_back(local(i+2));
                ix.push_back(local(i+1));ix.push_back(local(i+3));ix.push_back(local(i+2));
            }
            break;
    }
}

uint32_t TypeBytes(uint32_t t) {
    if (t == kTypeFloat2H) return 12;
    uint32_t kind = t & 15;
    uint32_t n = (t >> 4) & 15;
    switch (kind) {
        case 0: return 4;
        case 1: case 5: return 2 * n;
        case 4: return n;
        case 6: return 4;
        default: return 4 * n;
    }
}


HostElement HostFormat(VertexFormat type){
    switch(type){
        case VertexFormat::Float1:return{DXGI_FORMAT_R32_FLOAT,kDecodeNone,4};
        case VertexFormat::Float2:return{DXGI_FORMAT_R32G32_FLOAT,kDecodeNone,8};
        case VertexFormat::Float3:return{DXGI_FORMAT_R32G32B32_FLOAT,kDecodeNone,12};
        case VertexFormat::Float4:return{DXGI_FORMAT_R32G32B32A32_FLOAT,kDecodeNone,16};
        case VertexFormat::FloatXYW:return{DXGI_FORMAT_R32G32B32_FLOAT,kDecodeFloat2H,12};
        case VertexFormat::Bgra8Unorm:return{DXGI_FORMAT_B8G8R8A8_UNORM,kDecodeNone,4};
        case VertexFormat::Snorm16x1:return{DXGI_FORMAT_R16_SNORM,kDecodeNone,2};
        case VertexFormat::Snorm16x2:return{DXGI_FORMAT_R16G16_SNORM,kDecodeNone,4};
        case VertexFormat::Snorm16x3:return{DXGI_FORMAT_R16G16B16A16_SNORM,kDecodeW1,8};
        case VertexFormat::Snorm16x4:return{DXGI_FORMAT_R16G16B16A16_SNORM,kDecodeNone,8};
        case VertexFormat::Unorm8x1:return{DXGI_FORMAT_R8_UNORM,kDecodeNone,1};
        case VertexFormat::Unorm8x2:return{DXGI_FORMAT_R8G8_UNORM,kDecodeNone,2};
        case VertexFormat::Unorm8x3:return{DXGI_FORMAT_R8G8B8A8_UNORM,kDecodeW1,4};
        case VertexFormat::Unorm8x4:return{DXGI_FORMAT_R8G8B8A8_UNORM,kDecodeNone,4};
        case VertexFormat::Sint16x1:return{DXGI_FORMAT_R16_SINT,kDecodeInt,2};
        case VertexFormat::Sint16x2:return{DXGI_FORMAT_R16G16_SINT,kDecodeInt,4};
        case VertexFormat::Sint16x3:return{DXGI_FORMAT_R16G16B16A16_SINT,kDecodeIntW1,8};
        case VertexFormat::Sint16x4:return{DXGI_FORMAT_R16G16B16A16_SINT,kDecodeInt,8};
        case VertexFormat::Snorm111110:return{DXGI_FORMAT_R32_UINT,kDecodePacked,4};
        default:return{};
    }
}
uint32_t TypeBytes(VertexFormat type){return StorageOf(type).bytes;}
bool ActiveInput(uint32_t type){return type&&type!=kTypeNone;}
bool ActiveInput(VertexFormat type){return type!=VertexFormat::None;}

bool TypedVertexConversionEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TYPED_VERTEX_CONVERSION");
        if(v&&!std::strcmp(v,"0"))return false;if(!v||!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_TYPED_VERTEX_CONVERSION must be 0 or 1");}();return enabled;
}
const uint8_t* ResolveVertexBytes(VertexMemoryResolver resolve, uint32_t resource, uint32_t offset) {
    if (!resolve) throw std::logic_error("Vertex buffer address resolver is unavailable");
    return resolve(resource, offset);
}

void ResetAssembled(Assembled& out) {
    out.vertices.clear();
    out.indices.clear();
    out.regs = 0;
    out.unit_converted_inputs = 0;
    out.vertex_count = 0;
    out.topology = Topology::Triangles;
    out.strip = false;
    out.native_fetch = false;
    out.upload_resource.reset();
    out.decode = 0;
    out.buffer_count = 0;
    out.index_src = nullptr;
    out.index16 = false;
    out.draw_count = 0;
    out.index_count = 0;
    out.base_vertex = 0;
}

// the draw as Assemble got it, plus the vertex range it reads
struct DrawRange {
    uint32_t prim = 0;
    uint32_t start = 0;
    uint32_t count = 0;
    const uint8_t* ip = nullptr;
    uint32_t first = 0;         // lowest index
    uint32_t first_vertex = 0;  // first vertex read, base vertex applied
    uint32_t span = 0;
};

// the input registers fed by a bound stream and the layout they come from
template<class Layout>struct Inputs {
    const Layout& layout;
    const int* regs;
    int nregs;
};

struct IndexBounds {
    uint32_t first = 0;
    uint32_t last = 0;
};

// the declaration's register layout, or the one an FVF handle stands for, built into fvf_layout
const VertexShader* PickLayout(const State& s, VertexShader& fvf_layout) {
    if (!UsesVertexLayout(s)) {
        FvfInputs(s.vs_handle, fvf_layout);
        return &fvf_layout;
    }
    return s.vs.get();
}

// D3DFVF: an FVF handle with position XYZRHW
bool Pretransformed(const State& s) {
    if(HasNativeVertexLayout(s))return s.vs->native_layout->Description().pretransformed;
    return !UsesVertexLayout(s) && (s.vs_handle & 0xE) == 0x4;
}

IndexBounds IndexRange(const uint8_t* ip, uint32_t count) {
    uint16_t lo16 = 0xFFFF;
    uint16_t hi16 = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t v;
        std::memcpy(&v, ip + i * 2, 2);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        temp_recomp::ConsumedInput(1,{i,0,0},{reinterpret_cast<const uint8_t*>(&v),2});
#endif
        lo16 = std::min(lo16, v);
        hi16 = std::max(hi16, v);
    }
    return {lo16, hi16};
}

// logical vertex numbers in draw order
uint32_t DrawVertex(const State& s, const DrawRange& d, uint32_t i) {
    if (!d.ip) return d.start + i;
    uint16_t v;
    std::memcpy(&v, d.ip + i * 2, 2);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumedInput(2,{i,s.base_vertex,0},{reinterpret_cast<const uint8_t*>(&v),2});
#endif
    return v + s.base_vertex;
}

// the input registers fed by a bound stream, also marked in out.regs
int CollectRegs(const State& s, const auto& layout, int* regs, Assembled& out,
                const VertexBuffer* host0, uint16_t declared = UINT16_MAX) {
    int nregs = 0;
    const auto consider = [&](unsigned reg) {
        const auto& input = layout.inputs[reg];
        if (input.stream < 0 || !ActiveInput(input.type)) return;
        const auto& stream = s.streams[size_t(input.stream)];
        if (!stream.vb && !stream.data && !(host0 && input.stream == 0)) return;
        regs[nregs++] = int(reg);
        out.regs |= uint16_t(1u << reg);
    };
    if (declared == UINT16_MAX) {
        for (unsigned reg = 0; reg < 16; ++reg) consider(reg);
    } else {
        for (uint32_t remaining = declared; remaining; remaining &= remaining - 1)
            consider(std::countr_zero(remaining));
    }
    return nregs;
}

uint32_t StrideOf(const State& s, const auto& layout, const auto& in, const VertexBuffer* host0) {
    if (host0 && in.stream == 0) return host0->stride;
    const auto& st = s.streams[size_t(in.stream)];
    return st.stride ? st.stride : layout.stream_stride[size_t(in.stream)];
}

constexpr uint32_t kStrideAlign = 4;            // the input assembler reads strides in dwords
constexpr uint32_t kElementOffsetEnd = 0x10000;  // the element offset is stored as uint16_t

bool RawFieldReadable(const State&s,const auto&layout,const auto&in,const VertexBuffer*host0){
    const auto he=HostFormat(in.type);const auto stride=StrideOf(s,layout,in,host0);
    bool readable=he.format&&stride&&stride%kStrideAlign==0&&in.offset<kElementOffsetEnd&&
                  in.offset%std::min<uint32_t>(he.bytes,4)==0;
    const auto&stream=s.streams[size_t(in.stream)];
    if(readable&&!(host0&&in.stream==0)&&stream.window)readable=stream.window->LinearAttribute(stream.data,in.offset);
    return readable;
}
bool RawReadable(const State& s, const auto& inputs, const VertexBuffer* host0) {
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        const auto stride=StrideOf(s,inputs.layout,in,host0);
        if (!RawFieldReadable(s,inputs.layout,in,host0)) {
            if(temp_recomp::VertexInputCensus::Enabled())temp_recomp::VertexInputCensus::Refused(uint32_t(in.type),stride);
            LOG_FIRST(32, "vertex: converted on the CPU: v%d type %02X offset %u stride %u", inputs.regs[k], uint32_t(in.type),
                      in.offset, stride);
            return false;
        }
    }
    return true;
}

// sparse indices: the vertices they read, copied in draw order
void GatherVertices(const State& s, const DrawRange& d, const uint8_t* data, uint32_t stride,
                    std::span<uint8_t> g) {
    for (uint32_t i = 0; i < d.count; i++) {
        std::memcpy(&g[size_t(i) * stride], data + size_t(DrawVertex(s, d, i)) * stride, stride);
    }
}

// returns the buffer slot the stream got
int AddRawBuffer(VertexMemoryResolver resolve, const State& s, const auto& layout, const auto& in, const DrawRange& d,
                 bool dense, Assembled& out, const VertexBuffer* host0, std::span<uint8_t>& storage) {
    const auto& st = s.streams[size_t(in.stream)];
    uint32_t stride = StrideOf(s, layout, in, host0);
    const uint8_t* data = host0 && in.stream == 0 ? host0->src : st.data ? st.data :
        ResolveVertexBytes(resolve, st.vb, 0);
    int slot = int(out.buffer_count);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumedInput(7,{uint32_t(in.stream),d.first_vertex,stride},{});
#endif
    if (dense) {
        out.buffers[out.buffer_count++] = {data + size_t(d.first_vertex) * stride, d.span * stride, stride};
    } else {
        const auto bytes = d.count * stride;
        const auto g = storage.first(bytes);
        storage = storage.subspan(bytes);
        GatherVertices(s, d, data, stride, g);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        temp_recomp::ConsumedInput(3,{uint32_t(in.stream),d.count,stride},g);
#endif
        out.buffers[out.buffer_count++] = {g.data(), bytes, stride};
    }
    return slot;
}

// primitives the input assembler draws without a rebuilt index list
bool NativePrimitive(uint32_t prim) {
    return prim == 1 || prim == 2 || prim == 4 || prim == 5 || prim == 6;
}

Topology NativeTopology(uint32_t prim) {
    if (prim == 1) return Topology::Points;
    if (prim <= 4) return Topology::Lines;
    return Topology::Triangles;
}

uint32_t MinVertices(uint32_t prim) {
    if (prim == 1) return 1u;
    if (prim <= 4) return 2u;
    return 3u;
}

bool DrawNative(const DrawRange& d, bool dense, Assembled& out) {
    out.strip = d.prim == 4 || d.prim == 6;
    out.topology = NativeTopology(d.prim);
    if (d.ip && dense) {
        out.index_src = d.ip;
        out.index16 = true;
        out.index_count = d.count;
        out.base_vertex = -int32_t(d.first);
    } else {
        out.draw_count = d.count;
    }
    return d.count >= MinVertices(d.prim);
}

bool UseIndexList(Assembled& out) {
    out.index_src = out.indices.data();
    out.index_count = uint32_t(out.indices.size());
    return out.index_count != 0;
}

// a vertex range at most this far over the draw's count is read in place, a sparser one gathered
constexpr uint64_t kDenseSpanPerVertex = 4;
constexpr uint64_t kDenseSpanSlack = 1024;

// Preserve the existing typed-input UV hint without floating-point operations
// on the producer thread or CPU reads of write-combined upload memory.
bool TypedUnitCoordinates(const Assembled&a){
    return temp_recomp::HasUnitTextureCoordinates<true>(a);
}
bool DirectTypedUploads(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_DIRECT_TYPED_GEOMETRY_UPLOAD");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_DIRECT_TYPED_GEOMETRY_UPLOAD must be0or1");}();return enabled;
}
void UploadTypedGeometry(Assembled&out,Backend&backend){
    Assembled shape;shape.regs=out.regs;shape.vertex_count=out.vertex_count;shape.topology=out.topology;
    shape.strip=out.strip;shape.pretransformed=out.pretransformed;shape.decode=out.decode;shape.elements=out.elements;
    shape.buffers=out.buffers;shape.buffer_count=out.buffer_count;shape.index_src=out.index_src;
    shape.index16=out.index16;shape.index_count=out.index_count;shape.draw_count=out.draw_count;shape.base_vertex=out.base_vertex;
    // Complete validation and index copying precede all source release. Shape
    // has no owned vectors,so canonical metadata never retains producer data.
    const bool unit=TypedUnitCoordinates(out);auto upload=backend.BeginGeometryUpload(shape);
    if(!upload)throw std::runtime_error("Native typed producer geometry allocation failed");
    upload->SetUnitCoordinates(unit);
    for(unsigned n=0;n<out.buffer_count;++n){auto destination=upload->Buffer(n);const auto&source=out.buffers[n];
        if(destination.size()!=source.bytes)throw std::logic_error("Native typed producer extent differs");
        std::memcpy(destination.data(),source.src,source.bytes);}
    out.upload_resource=upload->Seal();for(auto&buffer:out.buffers)buffer.src=nullptr;
    out.index_src=nullptr;out.indices.clear();
    static bool reported=false;if(!reported){LOGR("native direct typed geometry upload: no queued CPU vertex snapshot");reported=true;}
}

bool AssembleRaw(VertexMemoryResolver resolve, const State& s, const auto& inputs, const DrawRange& d, Assembled& out, const VertexBuffer* host0) {
    bool dense = uint64_t(d.span) <= uint64_t(d.count) * kDenseSpanPerVertex + kDenseSpanSlack;
    std::span<uint8_t> storage;
    if (!dense) {
        size_t size = 0;
        uint16_t streams = 0;
        for (int k = 0; k < inputs.nregs; ++k) {
            const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
            if (streams >> in.stream & 1) continue;
            streams |= uint16_t(1u << in.stream);
            const auto bytes = uint64_t(d.count) * StrideOf(s, inputs.layout, in, host0);
            if (bytes > UINT32_MAX || bytes > SIZE_MAX - size) return false;
            size += size_t(bytes);
        }
        auto& gathered = out.gathered[0];
        gathered.resize(size);
        storage = gathered;
    }
    int slot[16];
    std::fill(std::begin(slot), std::end(slot), -1);
    for (int k = 0; k < inputs.nregs; k++) {
        int reg = inputs.regs[k];
        const auto& in = inputs.layout.inputs[size_t(reg)];
        if (slot[in.stream] < 0) {
            slot[in.stream] = AddRawBuffer(resolve, s, inputs.layout, in, d, dense, out, host0, storage);
        }
        HostElement he = HostFormat(in.type);
        out.elements[size_t(reg)] = {he.format, uint8_t(slot[in.stream]), uint16_t(in.offset)};
        out.decode |= uint64_t(he.decode) << (reg * 4);
    }
    out.vertex_count = dense ? d.span : d.count;
    if (NativePrimitive(d.prim)) return DrawNative(d, dense, out);
    auto local = [&](uint32_t i) { return dense ? DrawVertex(s, d, i) - d.first_vertex : i; };
    ListIndices(d.prim, d.count, local, out.indices, out.topology);
    return UseIndexList(out);
}

// a vertex range at most this far over the draw's count is converted whole, in range order
constexpr uint64_t kRangedSpanPerVertex = 2;
constexpr uint64_t kRangedSpanSlack = 64;

// Align native typed fields once; preserve the CPU path's row/index selection.
// Integer/normalised fields retain their storage and existing GPU decoder.
bool RepackInputsEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_REPACK_VERTEX_INPUTS");
        if(!v||!std::strcmp(v,"0"))return false;
        if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_REPACK_VERTEX_INPUTS must be0or1");}();return enabled;
}
HostElement RepackFormat(uint32_t){return {};}
HostElement RepackFormat(VertexFormat type){
    // BGRA is converted field-by-field to the existing Float4 input, avoiding
    // an unsupported/new input format or a new shader decoder.
    if(type==VertexFormat::Bgra8Unorm)return {DXGI_FORMAT_R32G32B32A32_FLOAT,kDecodeNone,16};
    return HostFormat(type);
}
void CopyRepacked(uint32_t,const uint8_t*,uint8_t*){throw std::logic_error("Legacy input entered native typed repack");}
void CopyRepacked(VertexFormat type,const uint8_t*source,uint8_t*destination){
    if(type==VertexFormat::Bgra8Unorm){float value[4];Convert(type,source,value);std::memcpy(destination,value,16);}
    else std::memcpy(destination,source,TypeBytes(type));
}
bool CanRepack(const State&s,const auto&inputs,const VertexBuffer*host0){
    bool alignment_work=false;
    for(int k=0;k<inputs.nregs;++k){const auto&in=inputs.layout.inputs[size_t(inputs.regs[k])];
        const auto he=RepackFormat(in.type);const auto stride=StrideOf(s,inputs.layout,in,host0);
        if(!he.format||!he.bytes||TypeBytes(in.type)>he.bytes)return false;
        if(!(host0&&in.stream==0)&&s.streams[size_t(in.stream)].window)return false;
        alignment_work|=stride&&((stride&3)||in.offset>=kElementOffsetEnd||in.offset%std::min<uint32_t>(he.bytes,4));
    }
    // Constant-only expansion was already measured and rejected separately.
    return alignment_work;
}
bool AssembleRepacked(VertexMemoryResolver resolve, const State&s,const auto&inputs,const DrawRange&d,Assembled&out,const VertexBuffer*host0){
    std::vector<uint32_t>seq(d.count);for(uint32_t i=0;i<d.count;++i)seq[i]=DrawVertex(s,d,i);
    const bool ranged=uint64_t(d.span)<=uint64_t(d.count)*kRangedSpanPerVertex+kRangedSpanSlack;
    const uint32_t n=ranged?d.span:d.count;uint32_t packed_stride=0;
    for(int k=0;k<inputs.nregs;++k){const unsigned reg=inputs.regs[k];const auto&in=inputs.layout.inputs[reg];const auto he=RepackFormat(in.type);
        out.elements[reg]={he.format,0,uint16_t(packed_stride)};out.decode|=uint64_t(he.decode)<<(reg*4);packed_stride=(packed_stride+he.bytes+3)&~3u;
    }
    const uint64_t bytes=uint64_t(n)*packed_stride;if(bytes>UINT32_MAX)throw std::length_error("Native typed vertex payload overflow");
    auto&packed=out.gathered[0];packed.assign(size_t(bytes),0);
    for(int k=0;k<inputs.nregs;++k){const unsigned reg=inputs.regs[k];const auto&in=inputs.layout.inputs[reg];const auto&st=s.streams[size_t(in.stream)];
        const auto stride=StrideOf(s,inputs.layout,in,host0);
        const auto*source=host0&&in.stream==0?host0->src+in.offset:st.data?st.data+in.offset:
            ResolveVertexBytes(resolve, st.vb, in.offset);
        for(uint32_t v=0;v<n;++v){const uint32_t id=ranged?d.first_vertex+v:seq[v];const auto*p=source+size_t(id)*stride;auto*destination=packed.data()+size_t(v)*packed_stride+out.elements[reg].offset;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(temp_recomp::ObservingConsumerInput()){std::array<uint8_t,16>consumed{};const auto size=TypeBytes(in.type);std::memcpy(consumed.data(),p,size);CopyRepacked(in.type,consumed.data(),destination);temp_recomp::ConsumedInput(4,{reg,id,stride},{consumed.data(),size});continue;}
#endif
            CopyRepacked(in.type,p,destination);
        }
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumedInput(3,{0,n,packed_stride},packed);
#endif
    out.vertex_count=n;out.buffer_count=1;out.buffers[0]={packed.data(),uint32_t(bytes),packed_stride};
    auto local=[&](uint32_t i){return ranged?seq[i]-d.first_vertex:i;};ListIndices(d.prim,d.count,local,out.indices,out.topology);
    const bool result=UseIndexList(out);
    static bool reported=false;const char*perf=std::getenv("XBE_PERF");if(result&&!reported&&perf&&std::strcmp(perf,"0")){LOGR("native typed vertex repack used");reported=true;}
    return result;
}

// Native byte-address fetch keeps original packed fields and indices. It
// removes CPU float4 expansion while retaining bounded immutable CPU ownership.
bool FetchFieldSupported(uint32_t){return false;}
bool FetchFieldSupported(VertexFormat format){return StorageOf(format).bytes!=0;}
bool FetchInexact(VertexFormat format,const uint8_t*p){
    const auto info=StorageOf(format);
    if(info.storage==VertexStorage::Bgra8Unorm||info.storage==VertexStorage::Unorm8){for(unsigned i=0;i<info.bytes;++i)if(p[i]&&p[i]!=255)return true;}
    if(info.storage==VertexStorage::Snorm16){for(unsigned i=0;i<info.components;++i){int16_t v;std::memcpy(&v,p+i*2,2);if(v&&v!=32767&&v!=-32767)return true;}}
    if(info.storage==VertexStorage::Snorm111110){uint32_t v;std::memcpy(&v,p,4);const int a=int(v<<21)>>21,b=int(v<<10)>>21,c=int(v)>>22;return(a&&a!=1023&&a!=-1023)||(b&&b!=1023&&b!=-1023)||(c&&c!=511&&c!=-511);}
    return false;
}
bool FetchInexact(uint32_t,const uint8_t*){return false;}
bool FetchNeedsInexact(uint32_t){return false;}
bool FetchNeedsInexact(VertexFormat type){auto s=StorageOf(type).storage;return s==VertexStorage::Bgra8Unorm||s==VertexStorage::Unorm8||s==VertexStorage::Snorm16||s==VertexStorage::Snorm111110;}
bool CanFetchNative(const State&s,const auto&inputs,const VertexBuffer*host0){
    // The exact shader normalization uses nearest rounding. Other FP modes keep
    // their original conversion semantics;unmasked host exceptions stay original.
    const auto fp=_mm_getcsr();if((fp&0x6000u)||(fp&0x1f80u)!=0x1f80u)return false;
    for(int k=0;k<inputs.nregs;++k){const auto&in=inputs.layout.inputs[inputs.regs[k]];
        if(!FetchFieldSupported(in.type)||in.offset>=kElementOffsetEnd)return false;
        const auto&stream=s.streams[size_t(in.stream)];
        if(!(host0&&in.stream==0)&&stream.window&&!stream.window->LinearAttribute(stream.data,in.offset))return false;
    }
    return true;
}
// Bulk copy only a complete native row within one validated logical stream.
// Indexed carryover/validation happens before here;inexact status is preserved.
bool CopyCompletePackedRows(VertexMemoryResolver resolve, const State&s,const auto&inputs,const DrawRange&d,Assembled&out,const VertexBuffer*host0,Backend*uploads,uint32_t vertices,bool&inexact){
    if(!temp_recomp::PackedVertexRowsEnabled()||inputs.nregs<2)return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    // The observer records each consumed field separately. Keep that route exact.
    if(temp_recomp::ObservingConsumerInput())return false;
#endif
    const auto&first=inputs.layout.inputs[inputs.regs[0]];const auto stride=StrideOf(s,inputs.layout,first,host0);
    if(!(stride&3))return false;
    std::array<std::pair<uint32_t,uint32_t>,16>fields{};
    for(int k=0;k<inputs.nregs;++k){const auto&in=inputs.layout.inputs[inputs.regs[k]];
        if(in.stream!=first.stream||StrideOf(s,inputs.layout,in,host0)!=stride)return false;
        fields[k]={in.offset,TypeBytes(in.type)};
    }
    if(!temp_recomp::CompletePackedVertexRow(std::span(fields).first(inputs.nregs),stride))return false;
    const auto&stream=s.streams[size_t(first.stream)];
    const uint8_t*base=host0&&first.stream==0?host0->src:stream.data?stream.data:
        ResolveVertexBytes(resolve, stream.vb, 0);
    const uint64_t bytes=uint64_t(vertices)*stride;if(bytes>UINT32_MAX)throw std::length_error("Packed complete-row extent");
    Assembled shape;shape.regs=out.regs;shape.vertex_count=out.vertex_count;shape.topology=out.topology;shape.strip=out.strip;shape.pretransformed=out.pretransformed;shape.native_fetch=true;
    shape.index_src=out.index_src;shape.index16=out.index16;shape.index_count=out.index_count;shape.draw_count=out.draw_count;shape.base_vertex=out.base_vertex;shape.buffer_count=1;
    shape.buffers[0]={reinterpret_cast<const uint8_t*>(uintptr_t(1)),uint32_t(bytes),stride};
    for(int k=0;k<inputs.nregs;++k){const unsigned reg=inputs.regs[k];const auto&in=inputs.layout.inputs[reg];shape.elements[reg]={uint8_t(in.type),0,uint16_t(in.offset)};}
    std::shared_ptr<temp_recomp::GeometryUpload>upload;uint8_t*destination;
    if(uploads){upload=uploads->BeginGeometryUpload(shape);if(!upload)throw std::runtime_error("Packed complete-row allocation failed");auto field=upload->Buffer(0);if(field.size()!=bytes)throw std::logic_error("Packed complete-row upload extent");destination=field.data();}
    else{out.gathered[0].resize(size_t(bytes));destination=out.gathered[0].data();}
    const auto*source=base+uint64_t(d.first_vertex)*stride;
    // No floating arithmetic: match the original union of normalization flags.
    for(int k=0;k<inputs.nregs&&!inexact;++k){const auto&in=inputs.layout.inputs[inputs.regs[k]];if(FetchNeedsInexact(in.type))
        for(uint32_t v=0;v<vertices&&!inexact;++v)inexact=FetchInexact(in.type,source+size_t(v)*stride+in.offset);}
    std::memcpy(destination,source,size_t(bytes));out.buffer_count=1;out.elements=shape.elements;out.buffers[0]={destination,uint32_t(bytes),stride};
    if(inexact)_mm_setcsr(_mm_getcsr()|0x20u);
    if(upload){out.upload_resource=upload->Seal();for(auto&buffer:out.buffers)buffer.src=nullptr;out.index_src=nullptr;out.indices.clear();}
    LOG_FIRST(1,"native complete packed vertex row copy active");return true;
}

bool AssembleFetched(VertexMemoryResolver resolve, const State&s,const auto&inputs,const DrawRange&d,Assembled&out,const VertexBuffer*host0,Backend*uploads){
    const bool ranged=uint64_t(d.span)<=uint64_t(d.count)*kRangedSpanPerVertex+kRangedSpanSlack;
    const uint32_t vertices=ranged?d.span:d.count;
    bool inexact=(_mm_getcsr()&0x20u)!=0;
    out.native_fetch=true;out.vertex_count=vertices;
    static bool reported=false;if(!reported){LOGR("native packed vertex fetch used: original fields, GPU decoding");reported=true;}
    if(NativePrimitive(d.prim)){if(!DrawNative(d,ranged,out))return false;}
    else{auto local=[&](uint32_t i){return ranged?DrawVertex(s,d,i)-d.first_vertex:i;};
        ListIndices(d.prim,d.count,local,out.indices,out.topology);if(!UseIndexList(out))return false;}
    if(ranged&&CopyCompletePackedRows(resolve, s,inputs,d,out,host0,uploads,vertices,inexact))return true;
    std::shared_ptr<temp_recomp::GeometryUpload>upload;
    if(uploads){
        // No vector aliases in the native resource layout. Indices are validated
        // in normal RAM and copied once; no CPU reads of write-combined storage.
        Assembled shape;shape.regs=out.regs;shape.vertex_count=out.vertex_count;
        shape.topology=out.topology;shape.strip=out.strip;shape.pretransformed=out.pretransformed;
        shape.native_fetch=true;shape.index_src=out.index_src;shape.index16=out.index16;
        shape.index_count=out.index_count;shape.draw_count=out.draw_count;shape.base_vertex=out.base_vertex;
        for(int k=0;k<inputs.nregs;++k){const unsigned reg=inputs.regs[k];const auto&in=inputs.layout.inputs[reg];
            const auto storage=TypeBytes(in.type);const uint64_t bytes=uint64_t(vertices)*storage;
            if(bytes>UINT32_MAX)throw std::length_error("Packed producer vertex extent");
            const unsigned slot=shape.buffer_count++;shape.elements[reg]={uint8_t(in.type),uint8_t(slot),0};
            // Layout validation checks field extents, not buffer contents.
            shape.buffers[slot]={reinterpret_cast<const uint8_t*>(uintptr_t(1)),uint32_t(bytes),storage};
        }
        upload=uploads->BeginGeometryUpload(shape);
        static bool upload_reported=false;if(!upload_reported){LOGR("native direct geometry upload: no intermediate packed vertex buffer");upload_reported=true;}
        if(!upload)throw std::runtime_error("Native producer geometry allocation failed");
    }
    std::span<uint8_t> gathered;
    if (!upload) {
        size_t size = 0;
        for (int k = 0; k < inputs.nregs; ++k) {
            const auto field = TypeBytes(inputs.layout.inputs[size_t(inputs.regs[k])].type);
            const auto bytes = uint64_t(vertices) * field;
            if (bytes > UINT32_MAX || bytes > SIZE_MAX - size)
                throw std::length_error("Packed gathered vertex extent");
            size += size_t(bytes);
        }
        auto& backing = out.gathered[0];
        backing.resize(size);
        gathered = backing;
    }
    // One original field per buffer avoids widening source reads or assuming
    // holes/padding belong to an allocation. GPU streams may have odd strides.
    for(int k=0;k<inputs.nregs;++k){
        const unsigned reg=inputs.regs[k];const auto&in=inputs.layout.inputs[reg];const auto&st=s.streams[size_t(in.stream)];
        const auto storage=TypeBytes(in.type);const auto stride=StrideOf(s,inputs.layout,in,host0);
        const uint8_t*src=host0&&in.stream==0?host0->src+in.offset:st.data?st.data+in.offset:
            ResolveVertexBytes(resolve, st.vb, in.offset);
        const unsigned slot=out.buffer_count++;
        out.elements[reg]={uint8_t(in.type),uint8_t(slot),0};
        const uint64_t bytes=uint64_t(vertices)*storage;if(bytes>UINT32_MAX)throw std::length_error("Packed gathered vertex extent");
        uint8_t* destination;
        if (upload) {
            const auto field = upload->Buffer(slot);
            if (field.size() != bytes) throw std::logic_error("Native producer field extent");
            destination = field.data();
        } else {
            destination = gathered.data();
            gathered = gathered.subspan(size_t(bytes));
        }
        // Copy original fields with fixed-width loads. No float expansion and
        // no unowned row gaps or widened reads enter the immutable record.
        auto pack=[&]<size_t Width>(){
            if(!inexact&&FetchNeedsInexact(in.type)){
                for(uint32_t v=0;v<vertices;++v){const auto id=ranged?d.first_vertex+v:DrawVertex(s,d,v);
                    std::array<uint8_t,Width>value;std::memcpy(value.data(),src+uint64_t(id)*stride,Width);
                    if(!inexact)inexact=FetchInexact(in.type,value.data());
                    std::memcpy(destination+size_t(v)*Width,value.data(),Width);}
            }else for(uint32_t v=0;v<vertices;++v){const auto id=ranged?d.first_vertex+v:DrawVertex(s,d,v);std::memcpy(destination+size_t(v)*Width,src+uint64_t(id)*stride,Width);}
        };
        switch(storage){case 1:pack.template operator()<1>();break;case 2:pack.template operator()<2>();break;case 3:pack.template operator()<3>();break;case 4:pack.template operator()<4>();break;case 6:pack.template operator()<6>();break;case 8:pack.template operator()<8>();break;case 12:pack.template operator()<12>();break;case 16:pack.template operator()<16>();break;default:throw std::logic_error("Unsupported packed native field width");}
        out.buffers[slot]={destination,uint32_t(bytes),storage};
    }
    if(inexact)_mm_setcsr(_mm_getcsr()|0x20u);
    if(upload){
        out.upload_resource=upload->Seal();
        for(auto&buffer:out.buffers)buffer.src=nullptr;
        out.index_src=nullptr;out.indices.clear();
    }
    return true;
}
bool BorrowPreparedConversionIndices(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_BORROW_CONVERSION_INDICES");
        if(v&&!std::strcmp(v,"0"))return false;if(!v||!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_BORROW_CONVERSION_INDICES must be 0 or 1");}();return enabled;
}
// converted on the CPU: each element to a float4, vertices in range order when the indices are dense
bool AssembleConverted(VertexMemoryResolver resolve, const State& s, const auto& inputs, const DrawRange& d, Assembled& out, const VertexBuffer* host0,const PreparedIndexRange16* prepared) {
    int nregs = inputs.nregs;
    bool borrow=false;
    if constexpr(std::is_same_v<std::remove_cvref_t<decltype(inputs.layout.inputs[0].type)>,VertexFormat>)
        borrow=(!d.ip||prepared)&&BorrowPreparedConversionIndices();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const bool observing = temp_recomp::ObservingConsumerInput();
#else
    constexpr bool observing = false;
#endif
    if (observing) borrow = false;

    const bool ranged = uint64_t(d.span) <= uint64_t(d.count) * kRangedSpanPerVertex + kRangedSpanSlack;
    // Solid, smooth strips keep their source topology. Wireframe can rasterize
    // differently, and flat interpolation depends on the provoking vertex.
    const bool native_strip = d.prim == 6 && d.count >= 3 &&
                              s.pixel_controls.shading == ShadingMode::Smooth &&
                              s.pipeline.fill == FillMode::Solid && !observing &&
                              s.controls.shade_mode != 0x1D00 && s.rs[kRsFillMode] != 0x1B01;
    // Only a prepared range may remain borrowed through synchronous assembly.
    // Other dense indexed inputs keep their snapshot at the original read point.
    const uint8_t* strip_indices = d.ip;
    if (native_strip && ranged && d.ip && !borrow)
        strip_indices = temp_recomp::CopyNativeStripIndices(d.ip, d.count, out.indices);

    std::vector<uint32_t> seq;
    if (!borrow && (!native_strip || !ranged)) {
        seq.resize(d.count);
        for (uint32_t i = 0; i < d.count; ++i) seq[i] = DrawVertex(s, d, i);
    }
    // PreparedIndexRange16 requires its source to remain unchanged for the
    // complete synchronous assembly. The caller already owns that16-bit array;
    // no extra32-bit copy or queued source alias is required. General source
    // pointers retain the original eagerly captured sequence above.
    const auto vertex=[&](uint32_t i){
        if(!borrow)return seq[i];
        if(!d.ip)return d.start+i;
        uint16_t value;std::memcpy(&value,d.ip+size_t(i)*2,2);return uint32_t(value)+s.base_vertex;
    };
    uint32_t n = ranged ? d.span : d.count;
    out.vertex_count = n;
    out.vertices.resize(size_t(n) * nregs * 4);
    bool typed=false;
    if constexpr(std::is_same_v<std::remove_cvref_t<decltype(inputs.layout.inputs[0].type)>,VertexFormat>){
        typed=TypedVertexConversionEnabled()&&(_mm_getcsr()&0x1f80u)==0x1f80u;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        // Preserve the existing observer's exact source reads/callback order.
        if(temp_recomp::ObservingConsumerInput())typed=false;
#endif
    }
    for (int k = 0; k < nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        const auto& st = s.streams[size_t(in.stream)];
        uint32_t stride = StrideOf(s, inputs.layout, in, host0);
        const uint8_t* src = host0 && in.stream == 0 ? host0->src + in.offset : st.data ? (st.window?st.window->Attribute(st.data,in.offset):st.data+in.offset) :
            ResolveVertexBytes(resolve, st.vb, in.offset);
        bool converted=false;
        if constexpr(std::is_same_v<std::remove_cvref_t<decltype(in.type)>,VertexFormat>)if(typed){
            converted=DispatchVertexConversion(in.type,[&]<VertexFormat Format>(){
#if defined(__clang__)
                // Keep scalar source-read order and avoid loop-versioning/scatter
                // overhead for strided interleaved output.
#pragma clang loop vectorize(disable) interleave(disable)
#endif
                for(uint32_t v=0;v<n;++v){const uint32_t id=ranged?d.first_vertex+v:vertex(v);
                    ConvertKnownVertexAttribute<Format>(src+size_t(id)*stride,&out.vertices[(size_t(v)*nregs+k)*4]);}
            });
        }
        if(!converted)for (uint32_t v = 0; v < n; v++) {
            uint32_t id = ranged ? d.first_vertex + v : vertex(v);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(temp_recomp::ObservingConsumerInput()){
                // Copy exactly this conversion's storage at its original read point.
                // The converter and trace consume the same local bytes; no reread.
                std::array<uint8_t,16> consumed{};const auto bytes=TypeBytes(in.type);
                if(bytes<=consumed.size()){
                    std::memcpy(consumed.data(),src+size_t(id)*stride,bytes);
                    Convert(in.type,consumed.data(),&out.vertices[(size_t(v)*nregs+k)*4]);
                    temp_recomp::ConsumedInput(4,{uint32_t(inputs.regs[k]),id,stride},{consumed.data(),bytes});
                    continue;
                }
                temp_recomp::consumer_input_scope->sink->Finish(2);
            }
#endif
            Convert(in.type, src + size_t(id) * stride, &out.vertices[(size_t(v) * nregs + k) * 4]);
        }
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(in.type)>, VertexFormat>) {
            const auto storage = StorageOf(in.type).storage;
            if (storage == VertexStorage::Unorm8 || storage == VertexStorage::Bgra8Unorm)
                out.unit_converted_inputs |= uint16_t(1u << inputs.regs[k]);
        }
        out.elements[size_t(inputs.regs[k])] = {DXGI_FORMAT_R32G32B32A32_FLOAT, 0, uint16_t(k * 16)};
    }
    out.buffer_count = 1;
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(out.vertices.data());
    out.buffers[0] = {bytes, uint32_t(out.vertices.size() * 4), uint32_t(nregs * 16)};
    if (native_strip) {
        const bool drawable = DrawNative(d, ranged, out);
        if (out.index_count) out.index_src = strip_indices;
        return drawable;
    }
    auto local = [&](uint32_t i) { return ranged ? vertex(i) - d.first_vertex : i; };
    ListIndices(d.prim, d.count, local, out.indices, out.topology);
    return UseIndexList(out);
}

}  // namespace

std::array<float,4> DecodeVertexAttribute(VertexFormat format, std::span<const uint8_t> bytes) {
    const auto size=StorageOf(format).bytes;
    if(!size||bytes.size()<size)throw std::invalid_argument("Native attribute storage is incomplete");
    std::array<float,4> value;Convert(format,bytes.data(),value.data());return value;
}

void FvfInputs(uint32_t fvf, VertexShader& vs) {
    vs.inputs.fill({});
    uint32_t off = 0;
    auto add = [&](int reg, uint32_t type) {
        vs.inputs[size_t(reg)] = {0, off, type};
        off += TypeBytes(type);
    };
    // D3DFVF: position 0xE, normal 0x10, point size 0x20, diffuse 0x40, specular 0x80, texture count bits 8 to 11,
    // sizes from bit 16
    switch (fvf & 0xE) {
        case 0x2: add(0, 0x32); break;
        case 0x4: add(0, 0x42); break;
        case 0x6: case 0x8: case 0xA: case 0xC: {
            add(0, 0x32);
            uint32_t weights = ((fvf & 0xE) - 0x4) / 2;
            add(1, 0x02 | (weights << 4));
            break;
        }
        default: break;
    }
    if (fvf & 0x10) add(2, 0x32);
    if (fvf & 0x20) add(6, 0x12);
    if (fvf & 0x40) add(3, 0x40);
    if (fvf & 0x80) add(4, 0x40);
    uint32_t tex = (fvf >> 8) & 15;
    static const uint32_t kTexType[4] = {0x22, 0x32, 0x42, 0x12};
    for (uint32_t i = 0; i < tex && i < 4; i++) add(int(9 + i), kTexType[(fvf >> (16 + i * 2)) & 3]);
    vs.stream_stride.fill(0);
    vs.stream_stride[0] = off;
}

bool AssembleLayout(VertexMemoryResolver resolve, const State& s,const auto& layout, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* ip, Assembled& out,
              const VertexBuffer* host0,bool pretransformed,Backend*uploads=nullptr,const PreparedIndexRange16*prepared=nullptr,
              uint16_t declared = UINT16_MAX) {
    ResetAssembled(out);
    if (!count || prim < 1 || prim > 10) return false;

    out.pretransformed = pretransformed;

    // the vertex range the draw reads
    IndexBounds bounds = {0, count - 1};
    if(ip){
        if(prepared){
            if(prepared->Data()!=ip||prepared->Count()!=count)throw std::invalid_argument("Prepared index range does not match assembly inputs");
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(auto*observer=temp_recomp::consumer_input_scope;observer&&observer->sink)bounds=IndexRange(ip,count);else
#endif
            bounds={prepared->Minimum(),prepared->Maximum()};
        }else bounds=IndexRange(ip,count);
    }
    DrawRange d;
    d.prim = prim;
    d.start = start;
    d.count = count;
    d.ip = ip;
    d.first = bounds.first;
    d.first_vertex = ip ? bounds.first + s.base_vertex : start;
    d.span = bounds.last - bounds.first + 1;

    if (host0) {
        if (!host0->src || !host0->stride || !host0->bytes) return false;
        // Raw uploads read whole strides; converted elements may cross a stride.
        // Check both ranges with wide arithmetic before either reader sees data.
        uint64_t end = uint64_t(d.first_vertex) + d.span;
        if (end * host0->stride > host0->bytes) return false;
        for (const auto& in : layout.inputs) {
            if (in.stream != 0 || !ActiveInput(in.type)) continue;
            uint64_t last = (end - 1) * host0->stride + in.offset + TypeBytes(in.type);
            if (last > host0->bytes) return false;
        }
    }
    int regs[16];
    int nregs = CollectRegs(s, layout, regs, out, host0, declared);
    if (!nregs) return false;
    Inputs inputs = {layout, regs, nregs};

    // the guest's own vertices when the input assembler can read every element of them
    bool raw = kRawVertices && RawReadable(s, inputs, host0);
    if(raw){const bool assembled=AssembleRaw(resolve, s,inputs,d,out,host0);
        if(assembled&&uploads&&DirectTypedUploads())UploadTypedGeometry(out,*uploads);return assembled;}
    if(kRawVertices&&temp_recomp::NativeVertexFetchEnabled()&&CanFetchNative(s,inputs,host0))return AssembleFetched(resolve, s,inputs,d,out,host0,uploads);
    if(kRawVertices&&RepackInputsEnabled()&&CanRepack(s,inputs,host0))return AssembleRepacked(resolve, s,inputs,d,out,host0);
    return AssembleConverted(resolve, s, inputs, d, out, host0,prepared);
}

// Classification only: no payload reads,conversion,FP changes or diagnostics.
bool UsesNativeGeometryUpload(const State&s,const VertexLayoutDescription&layout){
    if(!kRawVertices)return false;
    int regs[16];int count=0;bool raw=true;
    for(int r=0;r<16;++r){const auto&in=layout.inputs[size_t(r)];
        if(in.stream<0||!ActiveInput(in.type))continue;
        if(size_t(in.stream)>=s.streams.size())return false;
        const auto&stream=s.streams[size_t(in.stream)];if(!stream.vb&&!stream.data)continue;
        regs[count++]=r;raw=raw&&RawFieldReadable(s,layout,in,nullptr);
    }
    if(!count)return false;if(raw)return DirectTypedUploads();
    if(!temp_recomp::NativeVertexFetchEnabled())return false;
    const Inputs inputs{layout,regs,count};return CanFetchNative(s,inputs,nullptr);
}
bool ShaderInputHint(const VertexLayout& layout,uint16_t& regs,uint64_t& decode) {
    regs=0;decode=0;
    if(!kRawVertices)return false;
    for (uint32_t remaining = layout.DeclaredRegisters(); remaining; remaining &= remaining - 1) {
        const auto r = std::countr_zero(remaining);
        const auto& input=layout.Description().inputs[r];
        const auto host=HostFormat(input.type);
        if(!host.format||!host.bytes)return false;
        regs|=uint16_t(1u<<r);decode|=uint64_t(host.decode)<<(4*r);
    }
    return regs!=0;
}

bool NativeRawVertexElement(VertexFormat type,uint8_t& format,uint8_t& decode,uint32_t& bytes) {
    const auto host=HostFormat(type);
    format=uint8_t(host.format);decode=uint8_t(host.decode);bytes=host.bytes;
    return kRawVertices&&host.format&&host.bytes;
}

bool AssembleNativeIndexed(VertexMemoryResolver resolve, const State&s,const VertexLayout&layout,uint32_t prim,const PreparedIndexRange16&range,
                           Assembled&out,Backend*uploads,const VertexBuffer*host0){
    return AssembleLayout(resolve, s,layout.Description(),prim,0,range.Count(),range.Data(),out,host0,layout.Description().pretransformed,uploads,&range,layout.DeclaredRegisters());
}

bool AssembleNativeLayout(VertexMemoryResolver resolve, const State&s,const VertexLayout&layout,uint32_t prim,uint32_t start,uint32_t count,
                          const uint8_t*indices,Assembled&out,const VertexBuffer*host0){
    return AssembleLayout(resolve, s,layout.Description(),prim,start,count,indices,out,host0,layout.Description().pretransformed,nullptr,nullptr,layout.DeclaredRegisters());
}

template<class Layout>
static bool DescribeShaderInputs(const State& s, const Layout& layout, uint32_t prim, uint32_t count,
                                 const VertexBuffer* host, bool pretransformed, Assembled& output, uint16_t declared = UINT16_MAX) {
    if (prim < 1 || prim > 10 || count < MinVertices(prim) || ((prim == 8 || prim == 9) && count < 4))
        return false;
    int registers[16];
    const int used = CollectRegs(s, layout, registers, output, host, declared);
    if (!used) return false;
    const Inputs inputs{layout, registers, used};
    const bool raw = kRawVertices && std::all_of(registers, registers + used, [&](int reg) {
        return RawFieldReadable(s, layout, layout.inputs[reg], host);
    });
    const bool fetch = !raw && kRawVertices && temp_recomp::NativeVertexFetchEnabled() && CanFetchNative(s, inputs, host);
    const bool repack = !raw && !fetch && kRawVertices && RepackInputsEnabled() && CanRepack(s, inputs, host);
    output.topology = NativeTopology(prim);
    output.vertex_count = count;
    output.pretransformed = pretransformed;
    output.native_fetch = fetch;
    for (int i = 0; i < used; ++i) {
        const int reg = registers[i];
        const auto& input = layout.inputs[reg];
        auto& element = output.elements[reg];
        if (raw || repack) {
            const auto item = raw ? HostFormat(input.type) : RepackFormat(input.type);
            element.format = item.format;
            output.decode |= uint64_t(item.decode) << (reg * 4);
        } else if (fetch) {
            element.format = uint8_t(input.type);
        } else {
            element.format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        }
    }
    return true;
}

bool DescribeQueuedShaderInputs(const State& s, uint32_t prim, uint32_t count,
                                const VertexBuffer* host, Assembled& output) noexcept {
    try {
        if (HasNativeVertexLayout(s)) {
            const auto& layout = s.vs->native_layout->Description();
            return DescribeShaderInputs(s, layout, prim, count, host, layout.pretransformed, output,
                                        s.vs->native_layout->DeclaredRegisters());
        }
        if (!UsesVertexLayout(s) && xdk::NativeFvfLayoutsEnabled()) {
            const auto layout = xdk::FvfVertexLayout(s.vs_handle);
            return DescribeShaderInputs(s, layout, prim, count, host, Pretransformed(s), output);
        }
    } catch (...) {
        // Optional lookahead can decline without affecting the draw.
    }
    return false;
}

bool Assemble(VertexMemoryResolver resolve, const State& s,uint32_t prim,uint32_t start,uint32_t count,const uint8_t* indices,Assembled& out,const VertexBuffer* host0){
    if(HasNativeVertexLayout(s))return AssembleNativeLayout(resolve, s,*s.vs->native_layout,prim,start,count,indices,out,host0);
    if(!UsesVertexLayout(s)&&xdk::NativeFvfLayoutsEnabled())
        return AssembleLayout(resolve, s,xdk::FvfVertexLayout(s.vs_handle),prim,start,count,indices,out,host0,Pretransformed(s));
    VertexShader fvf_layout;const VertexShader* layout=PickLayout(s,fvf_layout);
    if(!layout){ResetAssembled(out);return false;}
    return AssembleLayout(resolve, s,*layout,prim,start,count,indices,out,host0,Pretransformed(s));
}

bool AssembleNativeLayoutToUpload(VertexMemoryResolver resolve, const State&s,const VertexLayout&layout,uint32_t prim,uint32_t start,uint32_t count,
    const uint8_t*indices,Assembled&out,Backend&uploads,const VertexBuffer*host0){
    return AssembleLayout(resolve, s,layout.Description(),prim,start,count,indices,out,host0,layout.Description().pretransformed,&uploads,nullptr,layout.DeclaredRegisters());
}
bool AssembleToUpload(VertexMemoryResolver resolve, const State&s,uint32_t prim,uint32_t start,uint32_t count,const uint8_t*indices,Assembled&out,Backend&uploads,const VertexBuffer*host0){
    if(HasNativeVertexLayout(s))return AssembleNativeLayoutToUpload(resolve, s,*s.vs->native_layout,prim,start,count,indices,out,uploads,host0);
    if(!UsesVertexLayout(s)&&xdk::NativeFvfLayoutsEnabled())
        return AssembleLayout(resolve, s,xdk::FvfVertexLayout(s.vs_handle),prim,start,count,indices,out,host0,Pretransformed(s),&uploads);
    VertexShader fvf_layout;const VertexShader*layout=PickLayout(s,fvf_layout);
    if(!layout){ResetAssembled(out);return false;}
    return AssembleLayout(resolve, s,*layout,prim,start,count,indices,out,host0,Pretransformed(s),&uploads);
}
}  // namespace gpu
