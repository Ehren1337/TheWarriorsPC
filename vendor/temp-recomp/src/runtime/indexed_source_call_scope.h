#pragma once

#include "indexed_deferred_packer.h"
#include "cpu/function_identity.h"

#include <algorithm>
#include <array>

namespace temp_recomp {

// Guards the original continuation after an indexed producer. An enrolled
// publication restores immutable rows. A replay may supply its own materializer.
class IndexedSourceCallScope {
public:
    using Materializer = void (*)(void*);

    IndexedSourceCallScope(const void* context, IndexedOutputObserver& observer,
                           std::span<const IndexedCallAccesses> plans, uint32_t holder,
                           std::span<const mem::PhysicalAllocationOwner> owners,
                           Materializer materialize, void* saved)
        : previous_(active_), context_(context), observer_(&observer), plans_(plans), holder_(holder),
          owners_(owners), materialize_(materialize), saved_(saved) {
        if (!context || !materialize) throw std::invalid_argument("Invalid indexed source call scope");
        active_ = this;
    }
    IndexedSourceCallScope(const void* context, IndexedDeferredPublication& publication,
                           std::span<const IndexedCallAccesses> plans = {}, uint32_t holder = 0,
                           std::span<const mem::PhysicalAllocationOwner> owners = {})
        : previous_(active_), context_(context), publication_(&publication), plans_(plans),
          holder_(holder), owners_(owners) {
        if (!context) throw std::invalid_argument("Invalid deferred indexed source call scope");
        active_ = this;
    }
    IndexedSourceCallScope(const IndexedSourceCallScope&) = delete;
    IndexedSourceCallScope& operator=(const IndexedSourceCallScope&) = delete;
    ~IndexedSourceCallScope() {
        active_ = previous_;
        if (publication_) publication_->Materialize();
    }

    static IndexedSourceCallScope* Current(const void* context) noexcept {
        return active_ && active_->context_ == context ? active_ : nullptr;
    }
    IndexedDeferredPublication* Publication() const noexcept { return publication_; }

    // The parser checks under its existing backing lease before reading a
    // physical input. After releasing that lease, materialize the same range
    // and retry at the same boundary. Packet readers without a lease can call
    // MaterializeForRead directly.
    static bool ReadsPendingOutput(uint32_t address, uint64_t bytes) noexcept {
        for (auto* scope = active_; scope; scope = scope->previous_)
            if (scope->RequiresMaterialization(address, bytes)) return true;
        return false;
    }

    static bool HasPendingOutput() noexcept {
        return ReadsPendingOutput(mem::kContiguousBase, mem::kPhysicalSize);
    }

    static IndexedDeferredPublication* SoleDeferredPublication() noexcept {
        IndexedDeferredPublication* result = nullptr;
        for (auto* scope = active_; scope; scope = scope->previous_) {
            if (!scope->HasOwnPendingOutput()) continue;
            if (result || !scope->publication_) return nullptr;
            result = scope->publication_;
        }
        return result;
    }

    static bool OwnsOnlyPendingOutput(const IndexedOutputObserver& owner) noexcept {
        bool found = false;
        for (auto* scope = active_; scope; scope = scope->previous_) {
            if (!scope->HasOwnPendingOutput()) continue;
            if (scope->observer_ != &owner || found) return false;
            found = true;
        }
        return found;
    }

    // Also used before a direct write, so fallback cannot overwrite that write.
    static void MaterializeForAccess(uint32_t address, uint64_t bytes) {
        // A nested call can observe a producer from the enclosing context;
        // the physical backing is shared even when the register contexts differ.
        for (auto* scope = active_; scope; scope = scope->previous_) {
            if (scope->RequiresMaterialization(address, bytes)) scope->RestoreForAccess();
        }
    }

    static void MaterializeForRead(uint32_t address, uint64_t bytes) {
        MaterializeForAccess(address, bytes);
    }

    static uint32_t GuardAddress(uint32_t address, uint32_t bytes) {
        MaterializeForAccess(address, bytes);
        return address;
    }

    static void MaterializeForRepeatedAccess(uint32_t start, uint32_t count, uint32_t width,
                                             bool backwards) {
        if (!active_ || !count) return;
        const uint64_t bytes = uint64_t(count) * width;
        constexpr uint64_t window = uint64_t(1) << 32;
        const uint64_t back = backwards ? bytes - width : 0;
        if (!width || back > start || bytes > window - (uint64_t(start) - back)) {
            MaterializeBeforeOpaqueCall();
            return;
        }
        MaterializeForAccess(uint32_t(start - back), bytes);
    }

    template<class Function>
    static void PrepareGuardedCall(uint32_t esp, Function* linked, Function* original,
                                   Function* adapter = nullptr, uint32_t frame_bytes = 4) {
        if (!active_) return;
        if (esp < 4 || !(x86_linked_function_equal(linked, original) ||
                         (adapter && x86_linked_function_equal(linked, adapter)))) {
            MaterializeBeforeOpaqueCall();
            return;
        }
        MaterializeForAccess(esp - 4, frame_bytes);
    }

    static void MaterializeBeforeOpaqueCall() {
        for (auto* scope = active_; scope; scope = scope->previous_)
            scope->RestoreBeforeOpaqueCall();
    }

    // Called while inspecting a source range under a backing lease. Only
    // RetryReadable may materialize it, after that inspection unwinds.
    static void RequireReadable(uint32_t address, uint64_t bytes) {
        if (ReadsPendingOutput(address, bytes)) throw ReadDependency{address, bytes};
    }

    template<class Read>
    static void RetryReadable(Read&& read) {
        for (;;) {
            try {
                read();
                return;
            } catch (const ReadDependency& pending) {
                // An admitted thread may have restored the range while the
                // reader's lease unwound. In either case retry the same read.
                MaterializeForRead(pending.address, pending.bytes);
            }
        }
    }

    template<class Context, class Original>
    void Run(Context& ctx, uint32_t site, uint32_t callee, bool original_link, Original&& original) {
        // Only this context's scope supplied a call proof.
        for (auto* scope = previous_; scope; scope = scope->previous_) scope->RestoreBeforeOpaqueCall();
        // The emitted original performs the actual return push once, after
        // admission or CPU materialization. Never wrap the proof address.
        const auto plans = original_link && ctx.esp >= 4 ? plans_ : std::span<const IndexedCallAccesses>{};
        const std::array<uint32_t, 8> entry{ctx.eax, ctx.ecx, ctx.edx, ctx.ebx,
                                            ctx.esp >= 4 ? ctx.esp - 4 : 0,
                                            ctx.ebp, ctx.esi, ctx.edi};
        if (observer_) {
            observer_->RunSourceCall(plans, site, callee, entry, holder_, owners_,
                [&] { materialize_(saved_); }, std::forward<Original>(original), true);
            return;
        }
        if (HasOwnPendingOutput()) {
            const auto plan = std::ranges::find_if(plans, [&](const IndexedCallAccesses& access) {
                return access.write_plan.site == site && access.write_plan.callee == callee;
            });
            if (plan == plans.end() || !publication_->CanKeepForCall(*plan, site, callee, entry, holder_, owners_))
                publication_->Materialize();
        }
        std::forward<Original>(original)();
    }

private:
    bool RequiresMaterialization(uint32_t address, uint64_t bytes) const noexcept {
        return publication_ ? publication_->RequiresMaterialization(address, bytes)
                            : observer_->RequiresMaterialization(address, bytes);
    }
    bool HasOwnPendingOutput() const noexcept {
        return RequiresMaterialization(mem::kContiguousBase, mem::kPhysicalSize);
    }
    void RestoreForAccess() {
        if (publication_) publication_->Materialize();
        else observer_->Materialize([&] { materialize_(saved_); });
    }
    void RestoreBeforeOpaqueCall() {
        if (publication_) publication_->Materialize();
        else observer_->MaterializeBeforeOpaqueCall([&] { materialize_(saved_); });
    }

    struct ReadDependency {
        uint32_t address;
        uint64_t bytes;
    };

    inline static thread_local IndexedSourceCallScope* active_ = nullptr;
    IndexedSourceCallScope* previous_;
    const void* context_;
    IndexedOutputObserver* observer_ = nullptr;
    IndexedDeferredPublication* publication_ = nullptr;
    std::span<const IndexedCallAccesses> plans_;
    uint32_t holder_;
    std::span<const mem::PhysicalAllocationOwner> owners_;
    Materializer materialize_ = nullptr;
    void* saved_ = nullptr;
};

template<class Context, class Original>
void RunIndexedSourceCall(Context& ctx, uint32_t site, uint32_t callee,
                          bool (*original_link)(), Original&& original) {
    if (auto* scope = IndexedSourceCallScope::Current(&ctx)) {
        scope->Run(ctx, site, callee, original_link && original_link(),
                   std::forward<Original>(original));
    } else {
        IndexedSourceCallScope::MaterializeBeforeOpaqueCall();
        std::forward<Original>(original)();
    }
}

} // namespace temp_recomp
