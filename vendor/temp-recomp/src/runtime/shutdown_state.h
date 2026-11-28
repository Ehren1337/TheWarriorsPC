// Process termination is distinct from a failed operation. Only the typed
// cancellation below may unwind a native entry successfully after shutdown
// has been requested. Other exceptions retain their original failure behavior.
#pragma once
#include <atomic>
#include <cstdint>
#include <type_traits>
namespace temp_recomp {
namespace detail {
inline std::atomic<bool> shutdown_requested{false};
inline std::atomic<bool> reset_requested{false};
}
struct ShutdownCancellation final {};
inline void RequestShutdown() noexcept { detail::shutdown_requested.store(true,std::memory_order_release); }
inline bool ShutdownRequested() noexcept { return detail::shutdown_requested.load(std::memory_order_acquire); }
// A relaunch keeps rendering alive until the replacement can take over.
inline void RequestReset() noexcept { detail::reset_requested.store(true, std::memory_order_release); }
inline bool ResetOrShutdownPending() noexcept {
    return detail::reset_requested.load(std::memory_order_acquire) || ShutdownRequested();
}
template<class Entry> auto RunShutdownAwareEntry(Entry&& entry)->decltype(entry()) {
    using Result=decltype(entry());
    static_assert(std::is_void_v<Result> || std::is_same_v<Result,uint32_t>);
    try {return entry();}
    catch(const ShutdownCancellation&) {
        if(!ShutdownRequested())throw;
        if constexpr(!std::is_void_v<Result>)return 0;
    }
}
} // namespace temp_recomp
