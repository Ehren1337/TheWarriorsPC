// Adapted from the project's XboxXBERecomp thread launcher. See vendor/xbox-xbe-recomp/LICENSE.
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace temp_recomp {

// Ownership of the callback passes to the new host thread on success.
[[nodiscard]] inline bool SpawnNativeHostThread(std::function<void()> fn, size_t stack_bytes) {
    auto* callback = new std::function<void()>(std::move(fn));
#ifdef _WIN32
    const auto entry = [](void* state) -> DWORD {
        const std::unique_ptr<std::function<void()>> owned(static_cast<std::function<void()>*>(state));
        (*owned)();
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
                const std::unique_ptr<std::function<void()>> owned(static_cast<std::function<void()>*>(state));
                (*owned)();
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
