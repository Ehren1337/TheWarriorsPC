#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace gpu {
struct State;
struct VertexBuffer;

// Optional native renderer capability. The caller lends shader-relevant draw
// state synchronously. Only owned shader source can outlive the call.
class QueuedDrawShaderPreparation {
public:
    virtual ~QueuedDrawShaderPreparation() = default;
    virtual bool QueuedDrawPreparationEnabled() const noexcept = 0;
    virtual void PrepareQueuedDrawShader(const State&, uint32_t prim, uint32_t count,
                                         const VertexBuffer* host_stream0) noexcept = 0;
};
} // namespace gpu

namespace temp_recomp {

// Producer-only deduplication for optional offers. The render thread still
// decides whether exact source, entry point and profile are available.
class RecentShaderOffers {
public:
    bool Includes(uint64_t key) const noexcept {
        const auto end = keys_.begin() + count_;
        return std::find(keys_.begin(), end, key) != end;
    }

    void Insert(uint64_t key) noexcept {
        keys_[next_] = key;
        next_ = (next_ + 1) % keys_.size();
        count_ = std::min(count_ + 1, keys_.size());
    }

private:
    std::array<uint64_t, 64> keys_{};
    size_t count_ = 0;
    size_t next_ = 0;
};

} // namespace temp_recomp
