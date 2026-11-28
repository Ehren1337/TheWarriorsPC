// Shared native D3D12 readback storage. No guest surface or title state.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <span>
#include <utility>

namespace temp_recomp {
using D3D12ReadbackBuffer = Microsoft::WRL::ComPtr<ID3D12Resource>;

// The slot holds only an idle resource whose GPU writes have completed.
inline D3D12ReadbackBuffer TakeCompatibleReadback(D3D12ReadbackBuffer& spare, uint64_t bytes) noexcept {
    if (spare && spare->GetDesc().Width == bytes) return std::move(spare);
    return {};
}

class D3D12ReadbackMapping {
    D3D12ReadbackBuffer buffer_;
    D3D12ReadbackBuffer* return_slot_ = nullptr;

public:
    std::span<const uint8_t> bytes;
    uint32_t pitch = 0;

    D3D12ReadbackMapping() = default;
    D3D12ReadbackMapping(const D3D12ReadbackMapping&) = delete;
    D3D12ReadbackMapping& operator=(const D3D12ReadbackMapping&) = delete;

    ~D3D12ReadbackMapping() {
        if (!buffer_) return;
        const D3D12_RANGE no_writes{0, 0};
        buffer_->Unmap(0, &no_writes);
        if (return_slot_ && !*return_slot_) *return_slot_ = std::move(buffer_);
    }

    // Call after the actual GPU wait succeeds. The optional slot must outlive
    // this mapping and remains available for other completed buffers meanwhile.
    HRESULT MapCompleted(D3D12ReadbackBuffer buffer, SIZE_T count, uint32_t row_pitch,
                         D3D12ReadbackBuffer* return_slot) noexcept {
        return MapCompletedRange(std::move(buffer), {0, count}, row_pitch, return_slot);
    }

    HRESULT MapCompletedRange(D3D12ReadbackBuffer buffer, D3D12_RANGE range, uint32_t row_pitch,
                              D3D12ReadbackBuffer* return_slot) noexcept {
        if (buffer_ || !buffer || range.End <= range.Begin) return E_INVALIDARG;
        uint8_t* data = nullptr;
        const auto result = buffer->Map(0, &range, reinterpret_cast<void**>(&data));
        if (FAILED(result)) return result;
        if (!data) {
            const D3D12_RANGE no_writes{0, 0};
            buffer->Unmap(0, &no_writes);
            return E_POINTER;
        }
        buffer_ = std::move(buffer);
        return_slot_ = return_slot;
        bytes = {data + range.Begin, range.End - range.Begin};
        pitch = row_pitch;
        return S_OK;
    }
};
} // namespace temp_recomp
