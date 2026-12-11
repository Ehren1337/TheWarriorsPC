// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <atomic>
#include <cstdint>

namespace temp_recomp {

// Only the presentation producer publishes its active function and caller.
// A single atomic value keeps the two IDs from different frames from mixing.
inline std::atomic<uint64_t> sampled_guest_call{0};
inline std::atomic<bool> guest_function_sampling_active{false};
inline thread_local bool sampled_guest_thread = false;

class GuestFunctionObservation {
public:
    explicit GuestFunctionObservation(uint32_t address) noexcept : owned_(sampled_guest_thread &&
        guest_function_sampling_active.load(std::memory_order_relaxed)) {
        if (!owned_) return;
        previous_ = sampled_guest_call.load(std::memory_order_relaxed);
        const uint64_t caller = uint32_t(previous_);
        sampled_guest_call.store((caller << 32) | address, std::memory_order_relaxed);
    }

    ~GuestFunctionObservation() {
        if (owned_) sampled_guest_call.store(previous_, std::memory_order_relaxed);
    }

    GuestFunctionObservation(const GuestFunctionObservation&) = delete;
    GuestFunctionObservation& operator=(const GuestFunctionObservation&) = delete;

private:
    uint64_t previous_ = 0;
    bool owned_;
};

void BeginGuestFunctionObservation();

} // namespace temp_recomp
