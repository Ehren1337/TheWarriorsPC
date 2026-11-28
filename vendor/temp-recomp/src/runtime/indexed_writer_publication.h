#pragma once

#include "cpu/x86_context.h"
#include "guest_write_quiescence.h"
#include "host_write_exclusion.h"
#include "indexed_packer_binding.h"
#include "indexed_source_call_scope.h"
#include "indexed_primitive_run.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <span>
#include <system_error>

namespace temp_recomp {

struct IndexedCommittedPacket {
    const IndexedPackerBindingRecipe* recipe = nullptr;
    IndexedBankBinding bank{};
    mem::PhysicalAllocationWitness bank_owner, ring_owner;
    uint32_t begin = 0, end = 0, primitive = 0, indices = 0, count = 0;
};

// A render can append many packets into one ring allocation. The backing
// lease checks the cached epoch and span on every use, including after a kick
// or refill. This does not pin the old ring or change its reuse policy.
class IndexedWriterRing {
public:
    mem::PhysicalAllocationWitness Observe(const mem::BackingLease& lease, uint32_t begin) noexcept {
        if (!lease.ConfirmsPhysicalAllocation(owner_,begin,8))
            owner_ = lease.ObservePhysicalAllocation(begin,8);
        return owner_;
    }
private:
    mem::PhysicalAllocationWitness owner_;
};

// One SDK consumer may enroll while it owns a prepared canonical generation.
// The callback runs synchronously after the original cursor store. No guest or
// renderer calls may be made from it. Witnesses must be rechecked before use.
class IndexedWriterObservationScope {
public:
    using Observe = void (*)(void*, const IndexedCommittedPacket&) noexcept;
    using Capture = void (*)(void*, const IndexedCommittedPacket&, std::span<const uint8_t>) noexcept;
    IndexedWriterObservationScope(Observe observe, void* context) noexcept :
        previous_(active_), observe_(observe), context_(context) { active_ = this; }
    IndexedWriterObservationScope(void* context, Capture capture) noexcept :
        previous_(active_), capture_(capture), context_(context) { active_ = this; }
    ~IndexedWriterObservationScope() { active_ = previous_; }
    IndexedWriterObservationScope(const IndexedWriterObservationScope&) = delete;
    IndexedWriterObservationScope& operator=(const IndexedWriterObservationScope&) = delete;
    static const IndexedWriterObservationScope* Current() noexcept {
        return active_ && (active_->observe_ || active_->capture_) ? active_ : nullptr;
    }
    void Record(const IndexedCommittedPacket& packet) const noexcept {
        if (observe_) observe_(context_, packet);
    }
    // Use only inside the writer's protected read. The receiver may copy but
    // cannot retain the span, enter the allocator, or call guest/renderer code.
    void CaptureWords(const IndexedCommittedPacket& packet, std::span<const uint8_t> bytes) const noexcept {
        if (capture_) capture_(context_, packet, bytes);
    }
private:
    inline static thread_local const IndexedWriterObservationScope* active_ = nullptr;
    const IndexedWriterObservationScope* previous_;
    Observe observe_ = nullptr;
    Capture capture_ = nullptr;
    void* context_;
};

class IndexedWriterRender {
    friend class IndexedWriterDispatch;
    friend class IndexedWriterInvocation;
    inline static thread_local const IndexedWriterRender* active_ = nullptr;
    const IndexedWriterRender* previous_;
    const X86Context* ctx_;
    uint8_t* base_;
    IndexedCommittedPacket source_{};
    mutable IndexedWriterRing ring_;
public:
    IndexedWriterRender(const X86Context& ctx, uint8_t* base, IndexedCommittedPacket source) noexcept :
        previous_(active_), ctx_(&ctx), base_(base), source_(source) { active_ = this; }
    ~IndexedWriterRender() { active_ = previous_; }
    IndexedWriterRender(const IndexedWriterRender&) = delete;
    IndexedWriterRender& operator=(const IndexedWriterRender&) = delete;
};

class IndexedWriterCall;

class IndexedWriterDispatch {
    friend class IndexedWriterCall;
    friend class IndexedWriterInvocation;
    inline static thread_local const IndexedWriterDispatch* active_ = nullptr;
    const IndexedWriterDispatch* previous_;
    const IndexedWriterRender* render_ = nullptr;
    const X86Context* ctx_;
    uint8_t* base_;
    mutable const IndexedWriterCall* call_ = nullptr;
public:
    IndexedWriterDispatch(const X86Context& ctx, uint8_t* base, uint32_t bank) noexcept :
        previous_(active_), ctx_(&ctx), base_(base) {
        const auto* render = IndexedWriterRender::active_;
        if (render && render->ctx_ == &ctx && render->base_ == base && render->source_.bank.record == bank)
            render_ = render;
        active_ = this;
    }
    ~IndexedWriterDispatch() { active_ = previous_; }
    IndexedWriterDispatch(const IndexedWriterDispatch&) = delete;
    IndexedWriterDispatch& operator=(const IndexedWriterDispatch&) = delete;
};

// The compiler emits this scope immediately before a proved call whose three
// pushes preserve their source registers. The original call and stack stores
// still run. Closing the packet verifies the actual return slot and words.
class IndexedWriterCall {
    friend class IndexedWriterInvocation;
public:
    IndexedWriterCall(const X86Context& ctx, uint8_t* base, uint32_t resume,
                      uint32_t primitive, uint32_t count, uint32_t indices) noexcept :
        entry_(ctx.esp - 4), resume_(resume), primitive_(primitive), count_(count), indices_(indices) {
        const auto* dispatch = IndexedWriterDispatch::active_;
        if (dispatch && dispatch->ctx_ == &ctx && dispatch->base_ == base &&
            IndexedWriterObservationScope::Current()) {
            dispatch_ = dispatch;
            previous_ = dispatch->call_;
            dispatch->call_ = this;
        }
    }
    ~IndexedWriterCall() { if (dispatch_) dispatch_->call_ = previous_; }
    IndexedWriterCall(const IndexedWriterCall&) = delete;
    IndexedWriterCall& operator=(const IndexedWriterCall&) = delete;
private:
    const IndexedWriterDispatch* dispatch_ = nullptr;
    const IndexedWriterCall* previous_ = nullptr;
    uint32_t entry_, resume_, primitive_, count_, indices_;
};

class IndexedWriterInvocation {
public:
    IndexedWriterInvocation(const X86Context& ctx, uint8_t* base,
                            std::span<const uint32_t> resumes) noexcept :
        dispatch_(IndexedWriterDispatch::active_), observer_(IndexedWriterObservationScope::Current()),
        base_(base), resumes_(resumes), entry_(ctx.esp) {
        if (!dispatch_ || dispatch_->ctx_ != &ctx || dispatch_->base_ != base ||
            !dispatch_->render_ || dispatch_->render_ != IndexedWriterRender::active_ ||
            !dispatch_->render_->source_.recipe || !dispatch_->render_->source_.bank_owner) {
            observer_ = nullptr;
            return;
        }
        const auto* call = dispatch_->call_;
        if (call && call->entry_ == entry_ && std::ranges::find(resumes_,call->resume_) != resumes_.end())
            call_ = call;
    }

    void AfterBegin(uint32_t cursor) noexcept {
        if (!observer_ || cursor < 8 || !entry_ || (entry_ & 3) || entry_ > UINT32_MAX - 16) return;
        const auto begin = cursor - 8;
        if (call_) {
            // Only the allocator witness is needed here. The arguments came
            // from the original pushes. No guest bytes are read until commit.
            WithBacking([&](const mem::BackingLease& lease) {
                DescribeBegin(lease,begin,call_->primitive_,call_->count_,call_->indices_);
            });
            return;
        }
        Capture([&](const mem::BackingLease& lease) {
            if (!IsOrdinaryPackerRange(lease, entry_, 16) ||
                std::find(resumes_.begin(),resumes_.end(),Read(entry_))==resumes_.end()) return;
            const uint32_t primitive=Read(entry_+4), count=Read(entry_+8), indices=Read(entry_+12);
            if (!primitive || primitive>10 || !count || count>65535 ||
                !IsOrdinaryPackerRange(lease,indices,count*2) ||
                IndexedSourceCallScope::ReadsPendingOutput(begin,8)) return;
            if (!DescribeBegin(lease,begin,primitive,count,indices)) return;
            if (Read(begin)!=BeginEnd || Read(begin+4)!=primitive) packet_.begin=0;
        });
    }

    void BeforeReserve(uint32_t cursor) noexcept { reserve_=cursor; }
    void AfterReserve(uint32_t returned) noexcept {
        if (!returned || returned!=reserve_) packet_.begin=0;
    }

    void AfterCommit(uint32_t cursor,uint32_t device) noexcept {
        const uint32_t maximum=16+packet_.count*2+IndexedPrimitiveRun::MaximumPackets*8;
        if (!packet_.begin || cursor<=packet_.begin || cursor-packet_.begin<24 ||
            cursor-packet_.begin>maximum) return;
        bool committed=false;
        Capture([&](const mem::BackingLease& lease) {
            const uint64_t bank_bytes=uint64_t(packet_.bank.count)*packet_.recipe->bank.vertex_stride;
            // Optional observation declines a deferred ring under the lease.
            // Required reads use the original path and its fallback guards.
            if ((call_ && (!IsOrdinaryPackerRange(lease,entry_,16) || Read(entry_)!=call_->resume_)) ||
                IndexedSourceCallScope::ReadsPendingOutput(packet_.begin,cursor-packet_.begin) ||
                !lease.ConfirmsPhysicalAllocation(packet_.ring_owner,packet_.begin,cursor-packet_.begin) ||
                !bank_bytes || bank_bytes>UINT32_MAX ||
                !lease.ConfirmsPhysicalAllocation(packet_.bank_owner,packet_.bank.data,uint32_t(bank_bytes)) ||
                !IsOrdinaryPackerRange(lease,device,4) || Read(device)!=cursor ||
                !IsOrdinaryPackerRange(lease,packet_.indices,packet_.count*2)) return;
            if (!ValidateCommands(cursor)) return;
            packet_.end=cursor;
            observer_->CaptureWords(packet_,{base_+packet_.indices,size_t(packet_.count)*2});
            committed=true;
        });
        if (committed) observer_->Record(packet_);
        packet_.begin=0;
    }

private:
    static constexpr uint32_t BeginEnd=0x417fcu;

    bool DescribeBegin(const mem::BackingLease& lease, uint32_t begin, uint32_t primitive,
                       uint32_t count, uint32_t indices) noexcept {
        if (!primitive || primitive>10 || !count || count>65535) return false;
        const auto owner = dispatch_->render_->ring_.Observe(lease,begin);
        if (!owner) return false;
        packet_=dispatch_->render_->source_;
        packet_.ring_owner=owner;
        packet_.begin=begin;
        packet_.primitive=primitive;
        packet_.indices=indices;
        packet_.count=count;
        return true;
    }

    uint32_t Read(uint32_t address) const noexcept {
        uint32_t value;
        std::memcpy(&value,base_+address,sizeof(value));
        return value;
    }

    bool ValidateCommands(uint32_t end) const noexcept {
        const auto begin=packet_.begin;
        if (((begin|end)&3) || Read(begin)!=BeginEnd || Read(begin+4)!=packet_.primitive ||
            Read(end-8)!=BeginEnd || Read(end-4)) return false;
        uint32_t seen=0, fragments=0;
        for (uint32_t at=begin+8; at<end-8;) {
            if (++fragments>IndexedPrimitiveRun::MaximumPackets) return false;
            const auto head=Read(at), words=(head>>18)&2047u;
            const uint32_t bytes=words*4;
            if (bytes>end-8-at-4) return false;
            at+=4;
            const auto* expected=base_+packet_.indices+seen*2;
            if (head==((words<<18)|0x40001800u)) {
                if (words*2>packet_.count-seen || std::memcmp(base_+at,expected,bytes)) return false;
                seen+=words*2;
            } else if (head==0x41808u) {
                if (seen==packet_.count) return false;
                uint16_t index;
                std::memcpy(&index,expected,sizeof(index));
                if (Read(at)!=index) return false;
                ++seen;
            } else return false;
            at+=bytes;
        }
        return seen==packet_.count;
    }

    template<class Check>
    void WithBacking(Check&& check) const noexcept {
        if (!observer_ || observer_!=IndexedWriterObservationScope::Current() ||
            dispatch_!=IndexedWriterDispatch::active_ || dispatch_->render_!=IndexedWriterRender::active_) return;
        try {
            const mem::BackingLease lease;
            if (lease.MappingToken().base==base_) check(lease);
        } catch (const std::bad_alloc&) {
        } catch (const std::system_error&) {
        }
    }

    template<class Check>
    void Capture(Check&& check) const noexcept {
        auto* host=mem::ActiveHostWriteExclusion();
        if (!host || !host->IsBoundCovering(base_,size_t(uint64_t(1)<<32))) return;
        WithBacking([&](const mem::BackingLease& lease) {
            const auto guest=NativeGuestExecutionDomain().TryCapture();
            if (!guest) return;
            const auto writer=host->TryCapture();
            if (writer) check(lease);
        });
    }

    const IndexedWriterDispatch* dispatch_;
    const IndexedWriterObservationScope* observer_;
    const IndexedWriterCall* call_ = nullptr;
    uint8_t* base_;
    std::span<const uint32_t> resumes_;
    uint32_t entry_,reserve_=0;
    IndexedCommittedPacket packet_{};
};

} // namespace temp_recomp
