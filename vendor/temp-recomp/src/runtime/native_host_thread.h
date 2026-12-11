// Adapted from the project's XboxXBERecomp thread launcher. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace temp_recomp {

namespace detail {

template<class Entry>
Entry TakeNativeHostThreadEntry(void* state) noexcept {
    const std::unique_ptr<Entry> pending(static_cast<Entry*>(state));
    return std::move(*pending);
}

} // namespace detail

// Ownership passes to the worker on success. The worker consumes the heap
// launch record before entering code that may terminate the native thread.
template<class Entry>
[[nodiscard]] bool SpawnNativeHostThread(Entry fn, size_t stack_bytes) {
    static_assert(std::is_nothrow_move_constructible_v<Entry>);
    auto* callback = new Entry(std::move(fn));
#ifdef _WIN32
    const auto entry = [](void* state) -> DWORD {
        auto call = detail::TakeNativeHostThreadEntry<Entry>(state);
        call();
        return 0;
    };
    const HANDLE thread = ::CreateThread(nullptr, stack_bytes, entry, callback, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread) {
        ::CloseHandle(thread);
        return true;
    }
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
        pthread_t thread;
        const bool created = pthread_attr_setstacksize(&attr, stack_bytes) == 0 &&
            pthread_create(&thread, &attr, [](void* state) -> void* {
                auto call = detail::TakeNativeHostThreadEntry<Entry>(state);
                call();
                return nullptr;
            }, callback) == 0;
        pthread_attr_destroy(&attr);
        if (created) {
            pthread_detach(thread);
            return true;
        }
    }
#endif
    delete callback;
    return false;
}

} // namespace temp_recomp
