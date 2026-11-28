// CPU-only publication. No D3D calls, borrowed storage, or per-update allocation.
#pragma once
#include "display_gamma.h"
#include <atomic>
#include <mutex>
#include <limits>
#include <cstring>
class DisplayGammaState {
    std::mutex mutex;
    TempDisplayGamma gamma{};
    std::atomic<uint64_t> version{0};
public:
    bool publish(const TempDisplayGamma &next) {
        if(!temp_display_gamma_valid(&next))return false;
        std::lock_guard<std::mutex> lock(mutex);
        uint64_t current=version.load(std::memory_order_relaxed);
        if(current&&std::memcmp(&gamma,&next,sizeof gamma)==0)return true;
        if(current==(std::numeric_limits<uint64_t>::max)())return false;
        gamma=next;version.store(current+1,std::memory_order_release);return true;
    }
    bool read_since(uint64_t previous,TempDisplayGamma &out,uint64_t &serial) {
        if(version.load(std::memory_order_acquire)==previous)return false;
        std::lock_guard<std::mutex> lock(mutex);
        serial=version.load(std::memory_order_relaxed);
        if(serial==previous)return false;
        out=gamma;return true;
    }
};
