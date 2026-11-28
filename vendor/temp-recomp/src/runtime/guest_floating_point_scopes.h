#pragma once

#include "x86_guest_context.h"

#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <utility>

namespace temp_recomp {

enum class FloatingPointScopeResult { Complete, InvalidState, OutOfMemory };

struct GuestFloatingPointState {
    uint32_t top = 0;
    uint16_t control = 0x027f, status = 0;
    uint32_t mxcsr = 0x1f80;
    std::array<uint8_t, sizeof(X86Context::st)> x87{};
    std::array<uint8_t, sizeof(X86Context::mm)> mmx{};
    std::array<uint8_t, sizeof(X86Context::xmm)> xmm{};

    explicit GuestFloatingPointState(const X86Context& ctx) noexcept
        : top(ctx.top), control(ctx.fcw), status(ctx.fsw), mxcsr(ctx.mxcsr) {
        std::memcpy(x87.data(), ctx.st, x87.size());
        std::memcpy(mmx.data(), ctx.mm, mmx.size());
        std::memcpy(xmm.data(), ctx.xmm, xmm.size());
    }
    GuestFloatingPointState() = default;

    void Apply(X86Context& ctx) const noexcept {
        ctx.top = top;
        ctx.fcw = control;
        ctx.fsw = status;
        ctx.mxcsr = mxcsr;
        std::memcpy(ctx.st, x87.data(), x87.size());
        std::memcpy(ctx.mm, mmx.data(), mmx.size());
        std::memcpy(ctx.xmm, xmm.data(), xmm.size());
    }
};

// The 32-byte guest save record is opaque. Its register image remains in this
// thread's scope so guest memory never holds a host pointer or host FP state.
class GuestFloatingPointScopes {
    struct Save {
        GuestFloatingPointState state;
        const X86Context* owner;
        uint32_t address;
        uint8_t level;
        uint64_t token = 0;
        std::unique_ptr<Save> previous;

        Save(const X86Context& context, uint32_t where, uint8_t irql)
            : state(context), owner(&context), address(where), level(irql) {}
    };

    std::unique_ptr<Save> top_;
    static inline std::atomic<uint64_t> sequence_{1};

    static uint64_t NextToken() noexcept {
        auto value = sequence_.load(std::memory_order_relaxed);
        while (value != std::numeric_limits<uint64_t>::max()) {
            if (sequence_.compare_exchange_weak(value, value+1, std::memory_order_relaxed))
                return value;
        }
        return 0;
    }

public:
    static constexpr size_t RecordBytes = 32;

    ~GuestFloatingPointScopes() {
        while (top_) {
            auto previous = std::move(top_->previous);
            top_ = std::move(previous);
        }
    }

    FloatingPointScopeResult Open(X86Context& ctx, uint32_t address, uint8_t level,
                  std::span<uint8_t,RecordBytes> record) noexcept {
        if (top_ && (top_->owner != &ctx || level < top_->level))
            return FloatingPointScopeResult::InvalidState;
        for (const auto* save = top_.get(); save; save = save->previous.get()) {
            if (uint64_t(address)+RecordBytes > save->address &&
                uint64_t(save->address)+RecordBytes > address)
                return FloatingPointScopeResult::InvalidState;
        }
        auto node = std::unique_ptr<Save>(new (std::nothrow) Save(ctx,address,level));
        if (!node) return FloatingPointScopeResult::OutOfMemory;
        node->token = NextToken();
        if (!node->token) return FloatingPointScopeResult::OutOfMemory;

        // Use the first two words for the modeled x87 environment. The token in
        // the last two words binds the whole saved image to this activation.
        const std::array<uint32_t,8> saved{ctx.fcw, (ctx.fsw & ~0x3800u) | (ctx.top&7u)<<11,
            0,0,0,0, uint32_t(node->token),uint32_t(node->token>>32)};
        std::memcpy(record.data(),saved.data(),RecordBytes);
        node->previous = std::move(top_);
        top_ = std::move(node);
        GuestFloatingPointState{}.Apply(ctx);
        return FloatingPointScopeResult::Complete;
    }

    FloatingPointScopeResult Close(X86Context& ctx, uint32_t address, uint8_t level,
                   std::span<const uint8_t,RecordBytes> record) noexcept {
        if (!top_ || top_->owner != &ctx || top_->address != address || top_->level != level)
            return FloatingPointScopeResult::InvalidState;
        uint64_t token;
        std::memcpy(&token,record.data()+24,sizeof token);
        if (token != top_->token) return FloatingPointScopeResult::InvalidState;
        auto node = std::move(top_);
        top_ = std::move(node->previous);
        node->state.Apply(ctx);
        return FloatingPointScopeResult::Complete;
    }
};

} // namespace temp_recomp
