// Compiler-emitted native scope;original arithmetic remains in generated code.
#pragma once
#include "../../../runtime/guest_cpu_gate.h"
#include "cpu/x86_ops.h"
#include "kernel/memory_lease.h"
#include "native_preparation_transaction.h"
#include <exception>
#include <optional>
#include <atomic>
namespace d3d {
temp_recomp::GuestRecursiveMutex&Lock();
extern std::atomic<bool> g_native_preparations_enabled;
inline bool NativePreparationsEnabled()noexcept{return g_native_preparations_enabled.load(std::memory_order_relaxed);}
void CheckNativePreparationConfiguration();
void InitializeNativePreparationComparison();
void PollNativePreparationComparison();
struct NativePreparationHost {
    uint8_t*base;mem::BackingLease&backing;
    bool Ready()const;uint32_t FpControl()const;uint32_t VectorCount()const;
    temp_recomp::NativeBatchSpan Device()const;bool Mapped(uint32_t,uint32_t)const;
    temp_recomp::NativeConstantBatchArena Arena()const;uint32_t Canonical(uint32_t)const;
    uint32_t Read(uint32_t)const;void Write(uint32_t,uint32_t)const;
    void SuspendBacking()const;void ResumeBacking()const;void Drain(uint32_t)const;
    void Rewind(uint32_t,uint32_t)const;void Publish(uint32_t)const;void Constants(uint32_t,uint32_t,uint32_t)const;
};
class NativePreparationScope {
    struct State {
        std::unique_lock<temp_recomp::GuestRecursiveMutex>graphics;mem::BackingLease backing;NativePreparationHost host;
        temp_recomp::NativePreparationTransaction transaction;const temp_recomp::NativePreparationRegion&region;int exceptions;
        State(const X86Context&ctx,uint8_t*base,const temp_recomp::NativePreparationRegion&r,std::unique_lock<temp_recomp::GuestRecursiveMutex>&&owner):graphics(std::move(owner)),backing(),host{base,backing},transaction(ctx,r,host),region(r),exceptions(std::uncaught_exceptions()){}
    };
    std::optional<State>state_;
    static thread_local NativePreparationScope*current_;
    void Begin(const X86Context&,uint8_t*,const temp_recomp::NativePreparationRegion&);
    void End();
public:
    NativePreparationScope(const X86Context&ctx,uint8_t*base,const temp_recomp::NativePreparationRegion&r){if(NativePreparationsEnabled())Begin(ctx,base,r);}
    NativePreparationScope(const NativePreparationScope&)=delete;
    NativePreparationScope&operator=(const NativePreparationScope&)=delete;
    ~NativePreparationScope()noexcept(false){if(state_)End();}
    static NativePreparationScope*Current()noexcept{return current_;}
    bool Active()const noexcept{return state_.has_value();}
    void Store(X86Context&,uint8_t*);
    uint32_t CompletedUploads()const noexcept{return state_?state_->transaction.Count():0;}
};
} // namespace d3d
