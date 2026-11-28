// Native GPU completion retirement. No guest execution and no image storage.
#pragma once
#include <array>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <wrl/client.h>
#include "../profiling/native_trace.h"
#include "d3d12_fence_wait.h"
#include "native_completion.h"

namespace temp_recomp {
inline bool UseGpuCompletionRetirement(const char* value) {
    if (!value || !*value || !std::strcmp(value,"0")) return false;
    if (!std::strcmp(value,"1")) return true;
    throw std::invalid_argument("TEMP_RECOMP_GPU_COMPLETION_RETIREMENT must be 0 or 1");
}

class D3D12CompletionRetirement {
public:
    static constexpr size_t kCapacity=256;
    struct Statistics {uint64_t accepted=0,completed=0,failed=0,pressure_waits=0;size_t peak_pending=0;HRESULT error=S_OK;bool stopped=false,accepting=true;};
private:
    struct Entry {uint64_t fence=0;CompletionMarker marker;};
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    D3D12FenceEvent event_;
    std::array<Entry,kCapacity> entries_{};
    mutable std::mutex mutex_;
    std::mutex stop_mutex_;
    std::condition_variable available_,space_;
    size_t head_=0,count_=0;
    bool closing_=false;
    Statistics statistics_;
    std::thread worker_;
    void Run() noexcept {
        using Name=HRESULT(WINAPI*)(HANDLE,PCWSTR);
        if(auto name=reinterpret_cast<Name>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"SetThreadDescription")))name(GetCurrentThread(),L"GPU completion");
        for (;;) {
            Entry entry;HRESULT failure;
            {
                std::unique_lock lock(mutex_);
                available_.wait(lock,[&]{return closing_||count_!=0;});
                if(!count_)break;
                entry=entries_[head_];failure=statistics_.error;
            }
            HRESULT result;
            {TEMP_XBE_ZONE("Native completion worker fence wait");TEMP_XBE_ZONE_ID(entry.fence);
             result=FAILED(failure)?failure:WaitForGpuCompletion(fence_.Get(),event_.Get(),entry.fence);}
            if(FAILED(result)) {
                std::lock_guard lock(mutex_);
                if(SUCCEEDED(statistics_.error))statistics_.error=result;
                closing_=true;
            }
            {TEMP_XBE_ZONE("Native completion worker publication");TEMP_XBE_ZONE_ID(entry.fence);
             entry.marker.Complete(SUCCEEDED(result));} // Never invokes guest code.
            {
                std::lock_guard lock(mutex_);
                if(SUCCEEDED(result))++statistics_.completed;else ++statistics_.failed;
                entries_[head_]={};head_=(head_+1)%kCapacity;--count_;
            }
            space_.notify_all();
        }
        {std::lock_guard lock(mutex_);statistics_.stopped=true;}
        space_.notify_all();
    }
public:
    explicit D3D12CompletionRetirement(ID3D12Fence* fence):fence_(fence) {
        if(!fence)throw std::invalid_argument("Native completion retirement requires a fence");
        if(!event_.Create())throw std::system_error(GetLastError(),std::system_category(),"Native completion retirement event");
        worker_=std::thread([this]{Run();});
    }
    D3D12CompletionRetirement(const D3D12CompletionRetirement&)=delete;
    D3D12CompletionRetirement& operator=(const D3D12CompletionRetirement&)=delete;
    ~D3D12CompletionRetirement(){Stop();}
    void Enqueue(uint64_t fence,CompletionMarker marker) {
        marker.Validate();
        if(!fence||fence==std::numeric_limits<uint64_t>::max())throw std::invalid_argument("Invalid native completion retirement value");
        std::unique_lock lock(mutex_);
        if(count_==kCapacity&&!closing_)++statistics_.pressure_waits;
        space_.wait(lock,[&]{return count_<kCapacity||closing_;});
        if(closing_||FAILED(statistics_.error))throw std::runtime_error("Native GPU completion retirement is stopped or failed");
        entries_[(head_+count_)%kCapacity]={fence,std::move(marker)};++count_;++statistics_.accepted;
        statistics_.peak_pending=std::max(statistics_.peak_pending,count_);
        available_.notify_one();
    }
    void Stop() noexcept {
        std::lock_guard owner(stop_mutex_);
        {std::lock_guard lock(mutex_);closing_=true;}
        available_.notify_all();space_.notify_all();
        // Ownership must not be destroyed by a sink on this worker. Sinks publish
        // readiness only; dispatchers execute application/guest work elsewhere.
        if(worker_.joinable()){if(worker_.get_id()==std::this_thread::get_id())std::terminate();worker_.join();}
    }
    Statistics Stats() const {std::lock_guard lock(mutex_);auto result=statistics_;result.accepting=!closing_&&SUCCEEDED(result.error);return result;}
};
} // namespace temp_recomp
