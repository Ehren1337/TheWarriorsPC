#pragma once

#include <d3d12.h>
#include <cstddef>
#include <cstdint>

namespace temp_recomp {

// Address arithmetic for the active shader-visible D3D12 heap. The renderer
// refreshes these bases when it selects a heap and retains that heap as usual.
class D3D12DescriptorAddresses {
    D3D12_CPU_DESCRIPTOR_HANDLE cpu_{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_{};
    uint32_t increment_ = 0;

public:
    void Reset(ID3D12DescriptorHeap& heap, uint32_t increment) noexcept {
        cpu_ = heap.GetCPUDescriptorHandleForHeapStart();
        gpu_ = heap.GetGPUDescriptorHandleForHeapStart();
        increment_ = increment;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(uint32_t slot) const noexcept {
        return {cpu_.ptr + size_t(slot) * increment_};
    }

    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(uint32_t slot) const noexcept {
        return {gpu_.ptr + uint64_t(slot) * increment_};
    }
};

} // namespace temp_recomp
