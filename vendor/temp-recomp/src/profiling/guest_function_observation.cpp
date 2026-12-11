// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#include "guest_function_observation.h"
#include "native_trace.h"

#include <chrono>
#include <thread>

namespace temp_recomp {

void BeginGuestFunctionObservation() {
    if (sampled_guest_thread || !TracyIsConnected) return;
    static std::atomic<bool> claimed{false};
    if (claimed.exchange(true, std::memory_order_relaxed)) return;

    guest_function_sampling_active.store(true, std::memory_order_relaxed);
    static std::jthread sampler([](std::stop_token stop) {
        while (!stop.stop_requested() && TracyIsConnected) {
            {
                ZoneScopedN("Recompiled game call sample");
                ZoneValue(sampled_guest_call.load(std::memory_order_relaxed));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        guest_function_sampling_active.store(false, std::memory_order_relaxed);
    });
    (void)sampler;
    sampled_guest_thread = true;
}

} // namespace temp_recomp
