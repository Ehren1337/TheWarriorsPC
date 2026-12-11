// Compiler-selected gather loop. Source arithmetic and selected-index loads stay original.
#pragma once
#include "xdk/native_primitive_scope.h"
#include "native_gather_primitive_transaction.h"
namespace d3d {
class NativeGatherPrimitiveScope {
    struct State {
        std::unique_lock<temp_recomp::GuestRecursiveMutex>graphics;mem::BackingLease backing;NativePrimitiveHost host;
        X86Context&ctx;temp_recomp::NativeGatherPrimitiveTransaction transaction;int exceptions;
        uint32_t calls=0,words=0;
        State(X86Context&c,uint8_t*base,const temp_recomp::NativeGatherPrimitiveRegion&r,const temp_recomp::NativeGatherBodyProof*proof=nullptr):graphics(Lock()),backing(),host{base,backing},ctx(c),transaction(c,r,host,proof),exceptions(std::uncaught_exceptions()){}
    };
    std::optional<State>state_;
    static thread_local NativeGatherPrimitiveScope*current_;
    void Begin(X86Context&,uint8_t*,const temp_recomp::NativeGatherPrimitiveRegion&,const temp_recomp::NativeGatherBodyProof*proof=nullptr);void End();
    template<temp_recomp::VertexAttributeWriterKind Known>void StoreKnown(X86Context&,uint8_t*);
public:
    NativeGatherPrimitiveScope(X86Context&ctx,uint8_t*base,const temp_recomp::NativeGatherPrimitiveRegion&r){if(NativePrimitivesEnabled())Begin(ctx,base,r);}
    NativeGatherPrimitiveScope(X86Context&ctx,uint8_t*base,const temp_recomp::NativeGatherPrimitiveRegion&r,const temp_recomp::NativeGatherBodyProof&proof){if(NativePrimitivesEnabled())Begin(ctx,base,r,&proof);}
    NativeGatherPrimitiveScope(const NativeGatherPrimitiveScope&)=delete;NativeGatherPrimitiveScope&operator=(const NativeGatherPrimitiveScope&)=delete;
    ~NativeGatherPrimitiveScope()noexcept(false){if(state_)End();}
    static NativeGatherPrimitiveScope*Current()noexcept{return current_;}
    bool Active()const noexcept{return state_.has_value();}
    void Index(X86Context&,uint8_t*,uint32_t);
    void Index(X86Context&,uint8_t*,const temp_recomp::NativeGatherCheckpoint&);
    template<const temp_recomp::NativeGatherCheckpoint&Checkpoint>void IndexStatic(X86Context&,uint8_t*);
    template<const auto&Proof>void StoreStatic(X86Context&,uint8_t*);
    void StoreFloat2(X86Context&,uint8_t*);void StoreFloat4(X86Context&,uint8_t*);
    void StoreBytes4(X86Context&,uint8_t*);void StoreColor(X86Context&,uint8_t*);
};
} // namespace d3d
