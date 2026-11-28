// Strict opt-in live adapter. Compiler metadata supplies addresses and original
// wrapper identity checks; the runtime never installs per-game callback hooks.
#pragma once
#include "gpu/native_semaphore_callback.h"
#include "kernel/memory_lease.h"
#include "kernel/status_error.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#if __has_include("image_native_callback_routing.h")
#include "image_native_callback_routing.h"
#define TEMP_RECOMP_HAS_NATIVE_CALLBACK_ROUTES 1
#else
#define TEMP_RECOMP_HAS_NATIVE_CALLBACK_ROUTES 0
#endif
namespace dispatch {X86Func*Find(uint32_t);}
namespace d3d::native_callback {
inline std::atomic<uint64_t>delivered{0},failures{0};
inline bool Enabled(){static const bool value=[]{const char*v=std::getenv("TEMP_RECOMP_NATIVE_SEMAPHORE_CALLBACKS");if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;throw std::invalid_argument("TEMP_RECOMP_NATIVE_SEMAPHORE_CALLBACKS must be0or1");}();return value;}
#if TEMP_RECOMP_HAS_NATIVE_CALLBACK_ROUTES
class IO {
    kernel::ObjectRef owner_;
public:
    mem::BackingLease*lease=nullptr;
    bool Mapped(uint32_t at,uint32_t n)const{return lease->Contains(at,n);}
    uint32_t Read(uint32_t at)const{return kernel::R32(at);}void Write(uint32_t at,uint32_t v){kernel::W32(at,v);}
    bool Original(uint32_t entry)const{auto it=std::find_if(image_native_callback_routes.begin(),image_native_callback_routes.end(),[&](const auto&r){return r.guest==entry;});return it!=image_native_callback_routes.end()&&it->original()&&dispatch::Find(entry)==it->host;}
    bool OriginalKernelServices()const{return kernel::NativeSemaphoreCallbackServicesOriginal();}
    bool PrepareSignal(uint32_t handle,uint32_t stack,uint32_t bytes,uint32_t error){
        owner_=kernel::FromHandle(handle);if(!owner_||owner_->type!=kernel::ObjType::Semaphore)return true;
        std::lock_guard lock(kernel::DispatchLock());if(owner_->signal<0||owner_->limit<=0||owner_->signal>owner_->limit)return false;
        const auto body=owner_->guest;return !body||(Mapped(body,20)&&!temp_recomp::native_callback_detail::Overlap(stack,bytes,body,20)&&!temp_recomp::native_callback_detail::Overlap(error,4,body,20));
    }
    uint32_t Signal(uint32_t){if(!owner_)return kernel::kInvalidHandle;if(owner_->type!=kernel::ObjType::Semaphore)return kernel::kObjectTypeMismatch;uint32_t status;kernel::SemaphoreReleaseObservation observed;kernel::ReleaseSemaphoreObserved(*owner_,1,status,observed);return status;}
    uint32_t Error(uint32_t status)const{return kernel::NtStatusToDosError(status);}
};
#endif
inline void Invoke(X86Context&ctx,uint32_t function,uint32_t context){
#if TEMP_RECOMP_HAS_NATIVE_CALLBACK_ROUTES
    // IO outlives the lease: releasing its last object owner may free mappings.
    IO io;uint32_t result=0;
    {mem::BackingLease lease;io.lease=&lease;if(!temp_recomp::ExecuteNativeSemaphoreCallback(ctx,function,context,image_semaphore_callback_methods,image_semaphore_callback_dispatches,io,result)){
        LOGE("native semaphore callback rejected: function%08X context%08X stack%08X fs%08X services_original%u",function,context,ctx.esp,ctx.fs_base,unsigned(io.OriginalKernelServices()));
        for(const auto&r:image_native_callback_routes)LOGE("callback route%08X original%u dispatch_matches%u",r.guest,unsigned(r.original()),unsigned(dispatch::Find(r.guest)==r.host));
        throw std::runtime_error("Native semaphore callback contract rejected; original code was not substituted");
    }}
    if(!result)++failures;const auto count=++delivered;
    if(count<=4||count%1024==0)LOGI("native semaphore callbacks: delivered %llu failures %llu; actual owned kernel operation, original routing verified",(unsigned long long)count,(unsigned long long)failures.load());
#else
    (void)ctx;(void)function;(void)context;throw std::runtime_error("Native semaphore callback routing metadata missing; rebuild this game");
#endif
}
}
