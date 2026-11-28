// Native scheduling for a pure source-memory poll. Never manufactures progress.
#pragma once
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
namespace kernel {
class MemoryPollWord {
    std::mutex mutex_;std::condition_variable changed_;
public:
    void Publish(void*word,uint32_t value){
        {std::lock_guard lock(mutex_);std::atomic_ref<uint32_t>(*static_cast<uint32_t*>(word)).store(value,std::memory_order_release);}
        changed_.notify_all();
    }
    bool Wait(const void*word){
        std::unique_lock lock(mutex_);
        return changed_.wait_until(lock,std::chrono::steady_clock::now()+std::chrono::milliseconds(1),[&]{
            return std::atomic_ref<uint32_t>(*const_cast<uint32_t*>(static_cast<const uint32_t*>(word))).load(std::memory_order_acquire)!=0;
        });
    }
    bool WaitLess(const void*word,uint32_t threshold){
        std::unique_lock lock(mutex_);
        return changed_.wait_until(lock,std::chrono::steady_clock::now()+std::chrono::milliseconds(1),[&]{
            const auto value=std::atomic_ref<uint32_t>(*const_cast<uint32_t*>(static_cast<const uint32_t*>(word))).load(std::memory_order_acquire);
            return std::bit_cast<int32_t>(value)>=std::bit_cast<int32_t>(threshold);
        });
    }
};
inline bool MemoryPollingEnabled(){
    static const bool enabled=[]{const char*p=std::getenv("TEMP_RECOMP_NATIVE_MEMORY_POLL");const std::string_view value=p?p:"";
        if(value=="0"||value=="reference")return false;
        if(value.empty()||value=="1"||value=="required")return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_MEMORY_POLL must be0,reference,1 or required");}();return enabled;
}
inline void WaitForMemoryPoll(MemoryPollWord&progress,const void*word){
    if(!MemoryPollingEnabled())return;
    if(!word||(reinterpret_cast<uintptr_t>(word)&3))throw std::invalid_argument("Unaligned native memory poll");
    // Recheck the actual source even when a writer cannot issue a notification.
    // Timeout/scheduler granularity is not a GPU fence or completion guarantee.
    progress.Wait(word);
}
inline void PublishMemoryPoll(MemoryPollWord&progress,void*word,uint32_t value){
    if(!word||(reinterpret_cast<uintptr_t>(word)&3))throw std::invalid_argument("Unaligned native memory publication");
    if(MemoryPollingEnabled())progress.Publish(word,value);
    else std::memcpy(word,&value,sizeof(value));
}
inline void WaitForMemoryPollLess(MemoryPollWord&progress,const void*word,uint32_t threshold){
    if(!MemoryPollingEnabled())return;
    if(!word||(reinterpret_cast<uintptr_t>(word)&3))throw std::invalid_argument("Unaligned native memory poll");
    progress.WaitLess(word,threshold);
}
} // namespace kernel
