// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#include "guest_coroutines.h"

#include <cstring>
#include <stdexcept>
#include <utility>

#include "core/log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace temp_recomp {
namespace {
// Reserved, committed as used. A coroutine runs the title's own code (scripts calling into the engine).
constexpr size_t kCoroutineHostStack = 16u << 20;
constexpr size_t kCoroutineHostCommit = 64u << 10;
// Guest stacks a coroutine may keep; the guest copies them itself, these bound the snapshot.
constexpr uint32_t kMaxCoroutineStack = 1u << 20;
}  // namespace

GuestCoroutines::GuestCoroutines() { root_.owner = this; }

GuestCoroutines::~GuestCoroutines() {
    // A thread may end on any fiber; Windows frees the stack it ends on.
    void* current = ::IsThreadAFiber() ? ::GetCurrentFiber() : nullptr;
    for (auto& fiber : fibers_)
        if (fiber->host && fiber->host != current) ::DeleteFiber(fiber->host);
}

size_t GuestCoroutines::Suspended() const noexcept {
    size_t count = 0;
    for (const auto& fiber : fibers_) count += fiber->state == Context::Suspended;
    return count;
}

void __stdcall GuestCoroutines::Enter(void* state) {
    auto& self = *static_cast<Context*>(state);
    auto& owner = *self.owner;
    for (;;) {
        Message out{Message::Returned};
        std::exception_ptr error;
        try {
            self.call(*self.ctx, self.base, self.target);
            out.target = self.return_to;
            out.esp = self.ctx->esp;
        } catch (const X86Resume& jump) {
            // A jump into frames outside the coroutine that will not come back: its host frames end here.
            out = {Message::Jump, jump.target, jump.esp};
        } catch (...) {
            out = {Message::Failed};
            error = std::current_exception();
        }
        self.state = Context::Idle;
        self.stack.clear();
        self.point_target = self.point_esp = 0;
        Context& parent = *std::exchange(self.parent, nullptr);
        parent.error = std::move(error);
        owner.SwitchTo(parent, out);
        // Reused by a later Start.
    }
}

void GuestCoroutines::SwitchTo(Context& to, Message message) {
    Context& from = *current_;
    from.host = ::GetCurrentFiber();
    to.inbox = message;
    current_ = &to;
    ::SwitchToFiber(to.host);
}

GuestCoroutines::Message GuestCoroutines::Take(Context& self) {
    const Message message = std::exchange(self.inbox, {});
    if (message.kind == Message::Failed) {
        if (auto error = std::exchange(self.error, nullptr)) std::rethrow_exception(error);
        throw std::logic_error("A guest coroutine failed without an error");
    }
    return message;
}

GuestCoroutines::Context& GuestCoroutines::Acquire() {
    if (!::IsThreadAFiber() && !::ConvertThreadToFiber(nullptr))
        throw std::runtime_error("The host thread could not become a fiber for a guest coroutine");
    for (auto& fiber : fibers_)
        if (fiber->state == Context::Idle && fiber->host && fiber.get() != current_) return *fiber;
    auto fiber = std::make_unique<Context>();
    fiber->owner = this;
    fiber->host = ::CreateFiberEx(kCoroutineHostCommit, kCoroutineHostStack, 0, Enter, fiber.get());
    if (!fiber->host) throw std::runtime_error("Host fiber creation failed for a guest coroutine");
    fibers_.push_back(std::move(fiber));
    if (fibers_.size() == 1) LOGI("coroutines: first guest coroutine on this thread");
    return *fibers_.back();
}

void GuestCoroutines::Start(X86Context& ctx, uint8_t* base, uint32_t target, Call call) {
    Context& self = *current_;
    Context& fiber = Acquire();
    fiber.parent = &self;
    fiber.state = Context::Running;
    fiber.stack_base = ctx.esp + 4;
    std::memcpy(&fiber.return_to, base + ctx.esp, 4);
    fiber.target = target;
    fiber.point_target = fiber.point_esp = 0;
    fiber.ctx = &ctx;
    fiber.base = base;
    fiber.call = call;
    SwitchTo(fiber, {});
    const Message message = Take(self);
    if (message.kind == Message::Returned) return;
    if (message.kind == Message::Jump) throw X86Resume{message.target, message.esp};
    throw std::logic_error("A guest coroutine stopped with an unexpected message");
}

void GuestCoroutines::Point(const X86Context& ctx, uint32_t continuation) {
    if (current_ == &root_) return;  // not inside a coroutine this runtime started: nothing can resume it
    current_->point_target = continuation;
    current_->point_esp = ctx.esp;
}

void GuestCoroutines::Transfer(X86Context& ctx, uint8_t* base, uint32_t target, uint32_t esp, Continue run) {
    Context& self = *current_;
    // Leaving a coroutine for frames above its stack.
    if (&self != &root_ && esp >= self.stack_base) {
        // Without a saved context nothing returns into these frames (a script thread that ends): unwind them.
        if (!self.point_target || self.point_esp >= self.stack_base || self.stack_base - self.point_esp > kMaxCoroutineStack)
            throw X86Resume{target, esp};
        self.state = Context::Suspended;
        self.stack.assign(base + self.point_esp, base + self.stack_base);
        Context& parent = *std::exchange(self.parent, nullptr);
        if (const size_t suspended = Suspended(); suspended > peak_suspended_) {
            peak_suspended_ = suspended;
            if ((suspended & (suspended - 1)) == 0)
                LOGI("coroutines: %zu suspended on this thread", suspended);
        }
        SwitchTo(parent, {Message::Jump, target, esp});
        const Message message = Take(self);
        if (message.kind != Message::Resume) throw std::logic_error("A suspended guest coroutine continued without a resume");
        self.point_target = self.point_esp = 0;
        // Unwinds to the frame that called the context-switch saver.
        throw X86Resume{message.target, message.esp};
    }
    // Entering a suspended coroutine whose stack the guest put back in place.
    for (auto& fiber : fibers_) {
        Context& next = *fiber;
        if (next.state != Context::Suspended || next.point_target != target || next.point_esp != esp ||
            next.stack.size() != next.stack_base - esp || std::memcmp(next.stack.data(), base + esp, next.stack.size()))
            continue;
        next.state = Context::Running;
        next.parent = &self;
        next.stack.clear();
        SwitchTo(next, {Message::Resume, target, esp});
        const Message message = Take(self);
        if (message.kind == Message::Jump) throw X86Resume{message.target, message.esp};
        if (message.kind != Message::Returned) throw std::logic_error("A resumed guest coroutine stopped with an unexpected message");
        // It returned to the instruction after the call that started it, in a frame of this stack.
        run(ctx, base, X86Resume{message.target, message.esp});
        return;
    }
    // A non-local jump into frames of this stack.
    for (const auto& fiber : fibers_)
        if (fiber->state == Context::Suspended && fiber->point_target == target) {
            LOG_FIRST(4, "coroutines: return into %08X (esp %08X) matches no suspended coroutine's stack", target, esp);
            break;
        }
    throw X86Resume{target, esp};
}

}  // namespace temp_recomp
