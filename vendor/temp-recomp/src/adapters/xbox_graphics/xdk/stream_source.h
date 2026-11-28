#pragma once
#include "gpu/vertex_memory.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
namespace xdk {
// Source allocation/address semantics end here. Consumer sees native pointers
// and an immutable address window,never a copied buffer header.
class NativeStreamSource final:public gpu::VertexStreamSource {
    const gpu::VertexMemoryWindow window_{static_cast<const uint8_t*>(kernel::HostPtr(0)),uint64_t(1)<<32};
public:
    gpu::VertexStream Capture(uint32_t resource,uint32_t stride)override {
        if(!resource)return {0,stride,nullptr,nullptr};
        const uint32_t address=mem::VirtualFromPhysical(kernel::R32(resource+4));
        return {0,stride,static_cast<const uint8_t*>(kernel::HostPtr(address)),&window_};
    }
};
} // namespace xdk
