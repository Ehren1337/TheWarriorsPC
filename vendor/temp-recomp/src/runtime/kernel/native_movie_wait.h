#pragma once
#include "../x86_guest_context.h"
#include "../guarded_movie_wait.h"

namespace kernel {

bool NativeMovieWaitEnabled() noexcept;
void WaitAfterIdleMovie(const temp_recomp::MovieWaitPass&, uint32_t result) noexcept;

class NativeMovieWaitScope {
public:
    NativeMovieWaitScope(X86Context& ctx, temp_recomp::MovieWaitBinding binding) noexcept
        : ctx_(&ctx), pass_(binding), previous_(current_) {
        if (previous_) {
            previous_->pass_.Refuse();
            pass_.Refuse();
        }
        current_ = this;
    }
    NativeMovieWaitScope(const NativeMovieWaitScope&) = delete;
    NativeMovieWaitScope& operator=(const NativeMovieWaitScope&) = delete;
    ~NativeMovieWaitScope() { current_ = previous_; }

    static temp_recomp::MovieWaitPass* Observe(const X86Context& ctx) noexcept {
        return current_ && current_->ctx_ == &ctx ? &current_->pass_ : nullptr;
    }

    void Finish(uint32_t result) noexcept {
        if (pass_.Complete(result)) WaitAfterIdleMovie(pass_,result);
    }

private:
    X86Context* ctx_;
    temp_recomp::MovieWaitPass pass_;
    NativeMovieWaitScope* previous_;
    static inline thread_local NativeMovieWaitScope* current_ = nullptr;
};

template<class Original>
void WithNativeMovieWait(X86Context& ctx, bool enabled, temp_recomp::MovieWaitBinding binding,
                         Original&& original) {
    if (!enabled) {
        if (auto* pass = NativeMovieWaitScope::Observe(ctx)) pass->Refuse();
        original();
        return;
    }
    NativeMovieWaitScope scope(ctx,binding);
    original();
    scope.Finish(ctx.eax);
}

} // namespace kernel
