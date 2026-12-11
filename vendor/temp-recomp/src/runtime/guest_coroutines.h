// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Host fibers behind guest coroutines that copy their own stack. A scheduler saves its registers, reserves stack and
// calls the coroutine; the coroutine saves its registers and stack pointer (a context-switch saver, whose call the
// compiler marks with x86_coroutine_point), lets the guest copy its stack away and jumps back into the scheduler's
// saved registers. To resume it, the scheduler copies the stack back to the same place and returns into it.
// Recompiled code returns along host frames, so each coroutine runs on a host fiber that keeps its frames while the
// guest keeps its stack in a copy (Call of Duty 3's script threads, Threads.inl).
#pragma once
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <vector>

#include "x86_guest_context.h"

namespace temp_recomp {

class GuestCoroutines {
public:
    using Call = void (*)(X86Context&, uint8_t*, uint32_t target);
    using Continue = void (*)(X86Context&, uint8_t*, const X86Resume&);

    GuestCoroutines();
    GuestCoroutines(const GuestCoroutines&) = delete;
    GuestCoroutines& operator=(const GuestCoroutines&) = delete;
    ~GuestCoroutines();

    // The scheduler's call into a coroutine, its return address already pushed. Returns when the coroutine returns;
    // throws X86Resume when it jumps back into frames outside its stack.
    void Start(X86Context& ctx, uint8_t* base, uint32_t target, Call call);
    // A context-switch saver is about to be called: a later resume enters `continuation` with the current esp.
    void Point(const X86Context& ctx, uint32_t continuation);
    // A return after a stack switch whose target is a continuation, `esp` after the return.
    void Transfer(X86Context& ctx, uint8_t* base, uint32_t target, uint32_t esp, Continue run);

    size_t Suspended() const noexcept;

private:
    struct Message {
        enum Kind : uint8_t { None, Returned, Jump, Resume, Failed } kind = None;
        uint32_t target = 0, esp = 0;
    };
    struct Context {
        GuestCoroutines* owner = nullptr;
        void* host = nullptr;
        Context* parent = nullptr;
        Message inbox;
        std::exception_ptr error;
        enum State : uint8_t { Idle, Running, Suspended } state = Idle;
        uint32_t stack_base = 0;  // esp before the start call pushed its return address
        uint32_t return_to = 0;   // that return address
        uint32_t target = 0;
        uint32_t point_target = 0, point_esp = 0;
        std::vector<uint8_t> stack;  // guest stack [point_esp, stack_base) as it suspended
        X86Context* ctx = nullptr;
        uint8_t* base = nullptr;
        Call call = nullptr;
    };

    static void __stdcall Enter(void* state);
    void SwitchTo(Context& to, Message message);
    Message Take(Context& self);
    Context& Acquire();

    Context root_;
    Context* current_ = &root_;
    std::vector<std::unique_ptr<Context>> fibers_;
    size_t peak_suspended_ = 0;
};

}  // namespace temp_recomp
