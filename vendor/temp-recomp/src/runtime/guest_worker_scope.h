#pragma once

#include <atomic>
#include <cstdint>

namespace temp_recomp {

struct GuestWorkerHooks {
    bool (*enter)(uint32_t entry, uint32_t context);
    void (*leave)();
};

class GuestWorkerScope {
public:
    // The provider registers a static table before guest threads are started.
    static void Bind(const GuestWorkerHooks& hooks) noexcept {
        hooks_.store(&hooks, std::memory_order_release);
    }

    GuestWorkerScope(uint32_t entry, uint32_t context)
        : provider_(hooks_.load(std::memory_order_acquire)),
          entered_(provider_ && provider_->enter(entry, context)) {}

    GuestWorkerScope(const GuestWorkerScope&) = delete;
    GuestWorkerScope& operator=(const GuestWorkerScope&) = delete;

    ~GuestWorkerScope() {
        if (entered_) provider_->leave();
    }

    // Explicit guest thread exit bypasses the native stack's destructors.
    static void BeforeThreadExit() {
        if (auto* provider = hooks_.load(std::memory_order_acquire)) provider->leave();
    }

private:
    inline static constinit std::atomic<const GuestWorkerHooks*> hooks_{nullptr};
    const GuestWorkerHooks* provider_;
    bool entered_;
};

}  // namespace temp_recomp
