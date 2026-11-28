// Bounded keyed notifications. No retained guest pointers, jobs or worker thread.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stdexcept>
namespace temp_recomp {
class CriticalProgress {
    struct NoWaitScope {};
    struct Slot {uint32_t key=0,users=0;uint64_t generation=0;};
    std::array<Slot,32> slots_{};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<unsigned> active_{0};
    class Ticket {
        CriticalProgress& owner_;
    public:
        size_t index;
        uint64_t generation=0;
        Ticket(CriticalProgress& owner,uint32_t key):owner_(owner),index(owner.slots_.size()) {
            if(!key)throw std::invalid_argument("Zero critical progress key");
            std::lock_guard lock(owner_.mutex_);
            for(size_t i=0;i<owner_.slots_.size();++i)if(owner_.slots_[i].users&&owner_.slots_[i].key==key){index=i;break;}
            if(index==owner_.slots_.size())for(size_t i=0;i<owner_.slots_.size();++i)if(!owner_.slots_[i].users){index=i;break;}
            if(index==owner_.slots_.size())throw std::runtime_error("Critical progress waiter capacity exceeded");
            auto& slot=owner_.slots_[index];if(!slot.users)slot.key=key;
            generation=slot.generation;
            ++slot.users;owner_.active_.fetch_add(1,std::memory_order_release);
        }
        ~Ticket(){std::lock_guard lock(owner_.mutex_);auto& s=owner_.slots_[index];if(!--s.users)s.key=0;owner_.active_.fetch_sub(1,std::memory_order_release);}
        Ticket(const Ticket&)=delete;
    };
public:
    void Notify(uint32_t key) {
        if(!active_.load(std::memory_order_acquire))return;
        bool found=false;
        {std::lock_guard lock(mutex_);for(auto& s:slots_)if(s.users&&s.key==key){++s.generation;found=true;}}
        if(found)changed_.notify_all();
    }
    // Ready must use a nonblocking guest try-enter, never a blocking enter.
    // Serialize its short guarded read with notifications. A worker finishing
    // between that read and cv.wait cannot lose its notification. Read-side
    // critical releases suppress self-notification; predicates cannot reenter us.
    template<class WaitScope = NoWaitScope, class Ready>
    bool Wait(uint32_t key,std::chrono::steady_clock::time_point deadline,Ready ready) {
        Ticket ticket(*this,key);
        std::unique_lock lock(mutex_);
        for(;;){
            if(ready())return true;
            if(std::chrono::steady_clock::now()>=deadline)return false;
            const auto generation=slots_[ticket.index].generation;
            bool notified;
            {
                // Only the host wait is free of guest access. The readiness
                // probes both before and after it run in the caller's domain.
                [[maybe_unused]] const WaitScope waiting;
                notified=changed_.wait_until(lock,deadline,[&]{return slots_[ticket.index].generation!=generation;});
            }
            if(!notified)return ready();
        }
    }
    // This wait observes a real publication, not a guest ready word. Capturing
    // the generation under registration's lock prevents an intervening notice
    // from being lost. A stale publication never satisfies a later registration.
    template<class WaitScope = NoWaitScope>
    bool WaitForNotice(uint32_t key,std::chrono::steady_clock::time_point deadline){
        Ticket ticket(*this,key);
        std::unique_lock lock(mutex_);
        [[maybe_unused]] const WaitScope waiting;
        return changed_.wait_until(lock,deadline,[&]{return slots_[ticket.index].generation!=ticket.generation;});
    }
    unsigned Active()const{return active_.load(std::memory_order_acquire);}
};
} // namespace temp_recomp
