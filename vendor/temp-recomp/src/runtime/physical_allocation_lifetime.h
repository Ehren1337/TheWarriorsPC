#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>

namespace temp_recomp {

class PhysicalAllocationLifetime {
    friend class PhysicalAllocationLifetimes;

public:
    bool Released() const noexcept { return state_.load(std::memory_order_acquire) != State::Live; }
    bool Reclaimed() const noexcept { return state_.load(std::memory_order_acquire) == State::Reclaimed; }

private:
    enum class State : uint8_t { Live, PendingRelease, Reclaimed };
    std::atomic<State> state_{State::Live};
};

// The native memory runtime registers this when both physical aliases exist.
// Standalone image/renderer users can continue without an allocator provider.
using PhysicalAllocationObserver = std::shared_ptr<const PhysicalAllocationLifetime>(*)(
    uint32_t address, const uint8_t* data, size_t size);
inline std::atomic<PhysicalAllocationObserver> physical_allocation_observer{nullptr};

using PhysicalBackingOperation = bool (*)(const void* context);
using PhysicalBackingAccess = bool (*)(const PhysicalAllocationLifetime& lifetime, uint32_t address,
                                       const uint8_t* data, size_t size,
                                       PhysicalBackingOperation operation, const void* context);
inline std::atomic<PhysicalBackingAccess> physical_backing_access{nullptr};

// A tracked destination can be accessed only while the allocator prevents
// release and reuse. Complete any GPU wait before requesting this access.
template <class Operation>
bool WithLivePhysicalBacking(const std::shared_ptr<const PhysicalAllocationLifetime>& lifetime,
                             uint32_t address, const uint8_t* data, size_t size,
                             const Operation& operation) {
    if (!lifetime) return operation();
    const auto access = physical_backing_access.load(std::memory_order_acquire);
    return access && access(*lifetime, address, data, size, [](const void* context) {
        return (*static_cast<const Operation*>(context))();
    }, &operation);
}

// The allocator lock protects the registry. A token can outlive a guest range
// and be read by the renderer without holding or retaining guest memory.
class PhysicalAllocationLifetimes {
public:
    bool Contains(uint32_t base, const PhysicalAllocationLifetime& lifetime) const noexcept {
        const auto it = live_.find(base);
        return it != live_.end() && it->second.get() == &lifetime;
    }

    std::shared_ptr<const PhysicalAllocationLifetime> Observe(uint32_t base) {
        const auto it = live_.find(base);
        if (it != live_.end()) return it->second;
        auto lifetime = std::make_shared<PhysicalAllocationLifetime>();
        live_.emplace(base, lifetime);
        return lifetime;
    }

    // A held allocation is logically released but its old storage can still
    // be consumed by work ordered ahead of the final owner retirement.
    void ReleasePending(uint32_t base) noexcept {
        const auto it = live_.find(base);
        if (it != live_.end())
            it->second->state_.store(PhysicalAllocationLifetime::State::PendingRelease, std::memory_order_release);
    }

    void Release(uint32_t base) noexcept {
        const auto it = live_.find(base);
        if (it == live_.end()) return;
        it->second->state_.store(PhysicalAllocationLifetime::State::Reclaimed, std::memory_order_release);
        live_.erase(it);
    }

    void Reset() noexcept {
        for (const auto& entry : live_)
            entry.second->state_.store(PhysicalAllocationLifetime::State::Reclaimed, std::memory_order_release);
        live_.clear();
    }

private:
    std::map<uint32_t, std::shared_ptr<PhysicalAllocationLifetime>> live_;
};

}  // namespace temp_recomp
