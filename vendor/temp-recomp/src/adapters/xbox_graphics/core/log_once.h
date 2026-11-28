// One announcement per process/call site. Once claimed,the hot path only reads.
#pragma once
#include <atomic>
namespace logx {
class OnceNotice {
    std::atomic<bool> claimed_{false};
public:
    bool Claim()noexcept {
        if(claimed_.load(std::memory_order_relaxed))return false;
        return !claimed_.exchange(true,std::memory_order_relaxed);
    }
};
} // namespace logx
