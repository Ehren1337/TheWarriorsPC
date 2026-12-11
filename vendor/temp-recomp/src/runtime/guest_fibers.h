// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Host fibers behind a guest thread's fibers.
#pragma once
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <unordered_map>

namespace temp_recomp {

// Recompiled code nests host frames as deep as the guest's calls, so a guest
// stack switch needs its own host stack as well. One object per guest thread;
// a guest fiber is known by the address of its record.
class GuestFibers {
    struct Fiber {
        GuestFibers* owner = nullptr;
        void* host = nullptr;
        std::function<void()> start;
    };

    std::unordered_map<uint32_t, Fiber> fibers_;
    void* origin_ = nullptr;  // the thread's own stack
    std::exception_ptr leaving_;

    static void __stdcall Enter(void* state);

public:
    GuestFibers() = default;
    GuestFibers(const GuestFibers&) = delete;
    GuestFibers& operator=(const GuestFibers&) = delete;
    ~GuestFibers();

    // Leaves the fiber at `from` and continues the one at `to`. `start` runs on
    // a new host stack when `fresh` says the guest has not run this fiber yet.
    void Switch(uint32_t from, uint32_t to, bool fresh, size_t stack_bytes, std::function<void()> start);
    // The guest released this record, or reuses its address for a new fiber.
    void Forget(uint32_t record);
    size_t Count() const { return fibers_.size(); }
};

}  // namespace temp_recomp
