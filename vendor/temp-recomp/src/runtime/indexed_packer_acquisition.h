#pragma once

#include "indexed_canonical_packer.h"
#include "indexed_source_call_scope.h"
#include "indexed_writer_publication.h"

#include <new>

namespace temp_recomp {

// Scoped to one recognized original outer invocation. Original calls can
// allocate, free, render and wait. We record identity but hold no allocation
// or execution lease across any of them.
class IndexedPackerAcquisition {
    const X86Context* ctx_;
    uint8_t* base_;
    const IndexedPackerBindingRecipe& recipe_;
    GuestWriteQuiescence& guest_;
    HostWriteExclusion* host_;
    uint32_t holder_ = 0, resource_ = 0, output_ = 0, acquire_esp_ = 0;
    IndexedBankBinding bank_{};
    mem::PhysicalAllocationWitness witness_;
    mutable bool packed_ = false;

    template<class Action>
    void CaptureArguments(Action action) {
        if (!host_) return;
        const mem::BackingLease backing;
        const auto mapping = backing.MappingToken();
        constexpr uint64_t guest_bytes = uint64_t(1) << 32;
        if (!mapping || mapping.base != base_ || guest_bytes > SIZE_MAX ||
            !host_->IsBoundCovering(base_, size_t(guest_bytes))) return;
        const auto guest = guest_.TryCapture();
        if (!guest) return;
        const auto host = host_->TryCapture();
        if (!host) return;
        action(backing);
    }

public:
    IndexedPackerAcquisition(X86Context& ctx, uint8_t* base, const IndexedPackerBindingRecipe& recipe)
        : IndexedPackerAcquisition(ctx, base, recipe, NativeGuestExecutionDomain(), mem::ActiveHostWriteExclusion()) {}

    IndexedPackerAcquisition(X86Context& ctx, uint8_t* base, const IndexedPackerBindingRecipe& recipe,
                             GuestWriteQuiescence& guest, HostWriteExclusion* host) noexcept
        : ctx_(&ctx), base_(base), recipe_(recipe), guest_(guest), host_(host) {}

    IndexedPackerAcquisition(const IndexedPackerAcquisition&) = delete;
    IndexedPackerAcquisition& operator=(const IndexedPackerAcquisition&) = delete;

    // The recognized acquire has five stacked arguments and a callee pop.
    // Snapshot its resource and output slot before executing the original.
    void BeforeAcquire(bool original_links, uint32_t holder) {
        witness_ = {};
        acquire_esp_ = 0;
        packed_ = false;
        if (!original_links || !holder || (ctx_->esp & 3) || ctx_->esp > UINT32_MAX - 20u) return;
        CaptureArguments([&](const mem::BackingLease& backing) {
            if (!IsOrdinaryPackerRange(backing, ctx_->esp, 20)) return;
            const auto* args = base_ + ctx_->esp;
            if (indexed_packer_detail::LoadWord(args + 4) || indexed_packer_detail::LoadWord(args + 8) ||
                indexed_packer_detail::LoadWord(args + 16)) return;
            holder_ = holder;
            resource_ = indexed_packer_detail::LoadWord(args);
            output_ = indexed_packer_detail::LoadWord(args + 12);
            acquire_esp_ = ctx_->esp;
        });
    }

    void AfterAcquire(uint32_t holder) {
        if (!acquire_esp_ || !resource_ || holder != holder_ || ctx_->esp != acquire_esp_ + 20) return;
        acquire_esp_ = 0;
        CaptureArguments([&](const mem::BackingLease& backing) {
            const auto bank = ReadIndexedBank(recipe_.bank, holder_, [&](uint32_t address) -> std::optional<uint32_t> {
                if (!IsIndexedBankRange(backing, address, 4)) return {};
                return indexed_packer_detail::LoadWord(base_ + address);
            });
            if (!bank || bank->resource != resource_ || bank->count != 0 ||
                uint64_t(bank->record) + recipe_.bank.data_field != output_) return;
            witness_ = backing.ObservePhysicalAllocation(bank->data, recipe_.bank.vertex_stride);
            bank_ = *bank;
        });
    }

    class ProducerInvocation {
        friend class IndexedPackerAcquisition;
        inline static thread_local const ProducerInvocation* active_ = nullptr;
        const ProducerInvocation* previous_;
        const IndexedPackerAcquisition* acquired_;
        int64_t packer_esp_;

        explicit ProducerInvocation(const IndexedPackerAcquisition* acquired) noexcept
            : previous_(active_), acquired_(acquired),
              packer_esp_(acquired ? int64_t(acquired->ctx_->esp) - 4 +
                                      acquired->recipe_.entry.call_esp_displacement : 0) {
            active_ = this;
        }
    public:
        ProducerInvocation(const ProducerInvocation&) = delete;
        ProducerInvocation& operator=(const ProducerInvocation&) = delete;
        ~ProducerInvocation() { active_ = previous_; }
    };

    ProducerInvocation EnterProducer(bool original_link) const noexcept {
        return ProducerInvocation(original_link && witness_ ? this : nullptr);
    }

    IndexedWriterRender EnterWriterRender(bool original, uint32_t object) {
        IndexedCommittedPacket source;
        if (original && packed_ && bank_.object==object && IndexedWriterObservationScope::Current()) {
            try {
                CaptureArguments([&](const mem::BackingLease& backing) {
                    const auto current = ReadIndexedBank(recipe_.bank,holder_,[&](uint32_t address) -> std::optional<uint32_t> {
                        if (!IsIndexedBankRange(backing,address,4)) return {};
                        return indexed_packer_detail::LoadWord(base_+address);
                    });
                    if (!current || !current->SameStorage(bank_) || !current->count) return;
                    const uint64_t bytes=uint64_t(current->count)*recipe_.bank.vertex_stride;
                    const auto owner=backing.RetainPhysicalAllocation(witness_);
                    if (!bytes || bytes>UINT32_MAX ||
                        !owner.LiveIdentity(backing,current->data,uint32_t(bytes))) return;
                    source.recipe=&recipe_;
                    source.bank=*current;
                    source.bank_owner=witness_;
                });
            } catch (const std::bad_alloc&) {
            } catch (const std::system_error&) {
            }
        }
        return IndexedWriterRender(*ctx_,base_,source);
    }

    static bool TryPacker(X86Context& ctx, uint8_t* base, const IndexedCanonicalPackerLayout& layout,
                          bool deferred_allowed = false) {
        const auto* invocation = ProducerInvocation::active_;
        if (!invocation || !invocation->acquired_) return false;
        const auto& acquired = *invocation->acquired_;
        if (acquired.ctx_ != &ctx || acquired.base_ != base || &acquired.recipe_ != &layout.recipe ||
            invocation->packer_esp_ != ctx.esp || IndexedSourceCallScope::HasPendingOutput()) return false;
        const auto* scope = IndexedSourceCallScope::Current(&ctx);
        auto* publication = scope && deferred_allowed ? scope->Publication() : nullptr;
        if (scope && !publication) return false;

        const mem::BackingLease backing;
        if (backing.MappingToken().base != base) return false;
        mem::PhysicalAllocationOwner owner;
        try {
            owner = backing.RetainPhysicalAllocation(acquired.witness_);
        } catch (const std::bad_alloc&) {
            return false;
        }
        if (!owner) return false;
        constexpr uint32_t packet_limit = 1u << 20;
        const bool deferred = publication && TryRunDeferredIndexedPacker(
            ctx, layout, acquired.bank_, owner, acquired.guest_, *acquired.host_, packet_limit, *publication);
        if (!deferred && !TryRunCanonicalIndexedPacker(ctx, layout, acquired.bank_, owner,
                                                       acquired.guest_, *acquired.host_))
            return false;
        acquired.packed_ = true;
        return true;
    }
};

} // namespace temp_recomp
