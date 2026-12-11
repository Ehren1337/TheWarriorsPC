// Explicit performance comparison only. Runtime supplies a unique host-thread
// token for diagnostics; uploads and frame changes share the device lock.
#pragma once
#include "../runtime/guest_cpu_gate.h"
#include "native_preparation_control.h"
#include <limits>
#include <utility>
#include <mutex>
namespace temp_recomp {
class NativeSourceTokens {
    std::atomic<uint64_t> next_;
public:
    explicit NativeSourceTokens(uint64_t initial=0):next_(initial){}
    uint64_t Acquire(){
        auto value=next_.load(std::memory_order_relaxed);
        do{if(value==UINT64_MAX)throw std::overflow_error("Native source producer token exhausted");}
        while(!next_.compare_exchange_weak(value,value+1,std::memory_order_relaxed));
        return value+1;
    }
};
inline uint64_t NativeSourceThreadToken(){
    static NativeSourceTokens tokens;
    thread_local const uint64_t token=tokens.Acquire();return token;
}
class NativeSourceComparison {
    NativePreparationControl control_;
    temp_recomp::GuestRecursiveMutex& mutex_;
    uint64_t last_=0,handoffs_=0;
    std::atomic<uint64_t> owner_{0};bool active_=false;
    std::array<uint64_t,2> calls_{},words_{};
    void Observe(uint64_t token){
        if(!token)throw std::runtime_error("Missing native source comparison producer");
        auto owner=owner_.load(std::memory_order_acquire);
        if(!owner){uint64_t empty=0;if(owner_.compare_exchange_strong(empty,token,std::memory_order_acq_rel))owner=token;else owner=empty;}
        if(last_&&last_!=token)++handoffs_;last_=token;
    }
public:
    NativeSourceComparison(bool native,std::filesystem::path path,temp_recomp::GuestRecursiveMutex&mutex):control_(native,std::move(path)),mutex_(mutex){
        if(!control_.Enabled())throw std::invalid_argument("Native source comparison needs a control file");
    }
    bool Native()const{std::lock_guard lock(mutex_);return control_.Native();}
    uint64_t Owner()const{return owner_.load(std::memory_order_acquire);}
    struct Stats{std::array<uint64_t,2>calls,words;uint64_t handoffs;};
    Stats Totals(uint64_t token){std::lock_guard lock(mutex_);Observe(token);return {calls_,words_,handoffs_};}
    class Call {
        std::unique_lock<temp_recomp::GuestRecursiveMutex> lock_;
        NativeSourceComparison*owner_;bool native_,completed_=false;
        friend class NativeSourceComparison;
        explicit Call(NativeSourceComparison&owner,std::unique_lock<temp_recomp::GuestRecursiveMutex>lock):lock_(std::move(lock)),owner_(&owner),native_(owner.Native()){}
    public:
        Call(const Call&)=delete;Call&operator=(const Call&)=delete;
        ~Call(){owner_->active_=false;}
        bool Native()const{return native_;}
        void Complete(uint32_t words){
            if(completed_||!words)throw std::logic_error("Invalid native source comparison completion");
            ++owner_->calls_[native_];owner_->words_[native_]+=words;completed_=true;
        }
    };
    Call Enter(uint64_t token){
        std::unique_lock lock(mutex_);Observe(token);if(active_)throw std::runtime_error("Nested native source comparison upload");
        active_=true;return Call(*this,std::move(lock));
    }
    template<class Validate>std::optional<bool>Poll(uint64_t token,bool idle,Validate&&validate,bool force=false){
        std::lock_guard lock(mutex_);Observe(token);return control_.Poll(idle&&!active_,std::forward<Validate>(validate),force);
    }
};
} // namespace temp_recomp
