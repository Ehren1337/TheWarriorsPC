// Compiler-selected counted loop. Own graphics/backing only until original End.
#pragma once
#include "../../../runtime/guest_cpu_gate.h"
#include "cpu/x86_ops.h"
#include "kernel/memory_lease.h"
#include "native_primitive_transaction.h"
#include <exception>
#include <optional>
#include <utility>
namespace d3d {
struct NativePrimitiveBinding {temp_recomp::VertexAttributeWriterKind kind;uint32_t entry,refill_return;};
bool NativePrimitiveBindingsValid(std::span<const NativePrimitiveBinding>);
temp_recomp::GuestRecursiveMutex&Lock();
extern const bool g_native_primitives_enabled;
inline bool NativePrimitivesEnabled()noexcept{return g_native_primitives_enabled;}
void CheckNativePrimitiveConfiguration();
void PollNativePrimitiveCaptureComparison();
struct NativePrimitiveHost {
    uint8_t*base;mem::BackingLease&backing;
    bool Ready(uint32_t)const;uint32_t VertexCount()const;uint32_t FpControl()const;
    temp_recomp::NativeBatchSpan Device()const;temp_recomp::NativeBatchSpan DeviceCell()const;
    bool Mapped(uint32_t,uint32_t)const;temp_recomp::NativeConstantBatchArena Arena()const;
    // Pure generated regions cannot mutate mappings from this thread. The
    // allocator lease excludes other-thread mapping changes; every explicit
    // release/reacquire advances the revision before validation can be reused.
    std::pair<const void*,uint64_t>StableMappingLease()const noexcept{
        const auto revision=backing.StableRevision();return {revision?static_cast<const void*>(&backing):nullptr,revision};
    }

    uint32_t Canonical(uint32_t)const;uint32_t Read(uint32_t)const;void Write(uint32_t,uint32_t)const;
    bool QueuedPrefixComplete(uint32_t,uint32_t)const;
    void SuspendBacking()const;void ResumeBacking()const;uint32_t Drain(uint32_t)const;
    void Rewind(uint32_t,uint32_t)const;void Publish(uint32_t)const;void MergeFpStatus(uint32_t)const;
    uint32_t Attributes(temp_recomp::VertexAttributeWriterKind,uint32_t,const std::array<uint32_t,4>&,uint32_t incoming_fp)const;
    template<temp_recomp::VertexAttributeWriterKind Known>uint32_t AttributesKnown(uint32_t,const std::array<uint32_t,4>&,uint32_t incoming_fp)const;
};
class NativePrimitiveScope {
    struct State {
        std::unique_lock<temp_recomp::GuestRecursiveMutex>graphics;mem::BackingLease backing;NativePrimitiveHost host;
        X86Context&ctx;temp_recomp::NativePrimitiveTransaction transaction;int exceptions;
        uint32_t calls=0,words=0;
        State(X86Context&c,uint8_t*base,const temp_recomp::NativePrimitiveRegion&r):graphics(Lock()),backing(),host{base,backing},ctx(c),transaction(c,r,host),exceptions(std::uncaught_exceptions()){}
    };
    std::optional<State>state_;
    static thread_local NativePrimitiveScope*current_;
    void Begin(X86Context&,uint8_t*,const temp_recomp::NativePrimitiveRegion&);void End();
    template<temp_recomp::VertexAttributeWriterKind Known>void StoreKnown(X86Context&,uint8_t*);
public:
    NativePrimitiveScope(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveRegion&r){if(NativePrimitivesEnabled())Begin(ctx,base,r);}
    NativePrimitiveScope(const NativePrimitiveScope&)=delete;NativePrimitiveScope&operator=(const NativePrimitiveScope&)=delete;
    ~NativePrimitiveScope()noexcept(false){if(state_)End();}
    static NativePrimitiveScope*Current()noexcept{return current_;}
    bool Active()const noexcept{return state_.has_value();}
    template<temp_recomp::VertexAttributeWriterKind Known,const temp_recomp::NativePrimitiveCallProof&Proof>void StoreStatic(X86Context&ctx,uint8_t*base);
    void Store(X86Context&,uint8_t*,temp_recomp::VertexAttributeWriterKind);
    void StoreFloat2(X86Context&,uint8_t*);
    void StoreFloat2(X86Context&,uint8_t*,const temp_recomp::NativePrimitiveCallProof&);
    void StoreFloat4(X86Context&,uint8_t*,const temp_recomp::NativePrimitiveCallProof&);
    void StoreBytes4(X86Context&,uint8_t*,const temp_recomp::NativePrimitiveCallProof&);
    void StoreColor(X86Context&,uint8_t*,const temp_recomp::NativePrimitiveCallProof&);

    void StoreFloat4(X86Context&,uint8_t*);
    void StoreBytes4(X86Context&,uint8_t*);
    void StoreColor(X86Context&,uint8_t*);

};
} // namespace d3d
