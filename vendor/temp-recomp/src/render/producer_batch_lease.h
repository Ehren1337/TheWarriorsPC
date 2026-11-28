// Lexical ownership for compiler-proven, bounded producer regions. Borrowed mutex.
#pragma once
#include <mutex>

namespace temp_recomp {
template<class Mutex> class ProducerBatchLease {
public:
    ProducerBatchLease(Mutex& mutex,bool enabled):previous_(current_),lock_(mutex,std::defer_lock) {
        if(enabled)lock_.lock();
        current_=this;
    }
    ~ProducerBatchLease(){current_=previous_;}
    ProducerBatchLease(const ProducerBatchLease&)=delete;
    ProducerBatchLease& operator=(const ProducerBatchLease&)=delete;

    static bool Held(const Mutex& mutex) noexcept {
        for(auto* p=current_;p;p=p->previous_)
            if(p->lock_.mutex()==&mutex&&p->lock_.owns_lock())return true;
        return false;
    }
    // Original fallbacks may wait/call unknown code. Drop every enclosing lease
    // for this mutex BEFORE entering them. The lexical scope stays disarmed;
    // later producer calls acquire their ordinary individual locks instead.
    static void ReleaseForFallback(const Mutex& mutex) {
        for(auto* p=current_;p;p=p->previous_)
            if(p->lock_.mutex()==&mutex&&p->lock_.owns_lock())p->lock_.unlock();
    }
private:
    inline static thread_local ProducerBatchLease* current_=nullptr;
    ProducerBatchLease* previous_;
    std::unique_lock<Mutex> lock_;
};

template<class Mutex> class ProducerCallLock {
public:
    explicit ProducerCallLock(Mutex& mutex):lock_(mutex,std::defer_lock) {
        if(!ProducerBatchLease<Mutex>::Held(mutex))lock_.lock();
    }
    ProducerCallLock(const ProducerCallLock&)=delete;
    ProducerCallLock& operator=(const ProducerCallLock&)=delete;
private:
    std::unique_lock<Mutex> lock_;
};
} // namespace temp_recomp
