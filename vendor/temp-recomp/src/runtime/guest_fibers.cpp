// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#include "guest_fibers.h"

#include <stdexcept>
#include <utility>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace temp_recomp {

void __stdcall GuestFibers::Enter(void* state) {
    auto& fiber = *static_cast<Fiber*>(state);
    auto& owner = *fiber.owner;
    try {
        const auto start = std::move(fiber.start);
        start();
        throw std::logic_error("A guest fiber returned from its start thunk");
    } catch (...) {
        // Shutdown cancels a thread by unwinding it. The thread's entry is on its own stack.
        owner.leaving_ = std::current_exception();
    }
    ::SwitchToFiber(owner.origin_);
}

GuestFibers::~GuestFibers() {
    if (!origin_) return;
    // A thread may end on any of its fibers. Windows frees the stack it ends on.
    void* current = ::IsThreadAFiber() ? ::GetCurrentFiber() : origin_;
    for (auto& [record, fiber] : fibers_)
        if (fiber.host != current && fiber.host != origin_) ::DeleteFiber(fiber.host);
    if (current != origin_) ::DeleteFiber(origin_);
}

void GuestFibers::Switch(uint32_t from, uint32_t to, bool fresh, size_t stack_bytes, std::function<void()> start) {
    if (!origin_) {
        origin_ = ::IsThreadAFiber() ? ::GetCurrentFiber() : ::ConvertThreadToFiber(nullptr);
        if (!origin_) throw std::runtime_error("The host thread could not become a fiber");
    }
    fibers_[from].host = ::GetCurrentFiber();
    if (from == to) return;
    if (fresh) Forget(to);
    auto& next = fibers_[to];
    if (!next.host) {
        next.owner = this;
        next.start = std::move(start);
        next.host = fresh ? ::CreateFiberEx(0x10000, stack_bytes, 0, Enter, &next) : nullptr;
        if (!next.host) {
            fibers_.erase(to);
            throw std::runtime_error(fresh ? "Host fiber creation failed"
                                           : "Guest fiber resumed on a thread that did not run it");
        }
    }
    ::SwitchToFiber(next.host);
    if (leaving_ && ::GetCurrentFiber() == origin_) std::rethrow_exception(std::exchange(leaving_, nullptr));
}

void GuestFibers::Forget(uint32_t record) {
    const auto found = fibers_.find(record);
    if (found == fibers_.end()) return;
    void* host = found->second.host;
    if (host == ::GetCurrentFiber()) return;  // deleting the running fiber would end the thread
    if (host != origin_) ::DeleteFiber(host);
    fibers_.erase(found);
}

}  // namespace temp_recomp
