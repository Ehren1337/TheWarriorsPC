// A publication and its waiter share this lock: notifications cannot be lost
// between checking the word and sleeping. No retained payload or dynamic map.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace temp_recomp {
class PollingWord {
public:
    void Publish(void* word,uint32_t value) {
        {
            std::lock_guard lock(mutex_);
            std::memcpy(word,&value,sizeof(value));
        }
        changed_.notify_all();
    }
    bool WaitUntil(const void* word,uint32_t expected,std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock(mutex_);
        return changed_.wait_until(lock,deadline,[&] {
            uint32_t value;std::memcpy(&value,word,sizeof(value));return value!=expected;
        });
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
};
} // namespace temp_recomp
