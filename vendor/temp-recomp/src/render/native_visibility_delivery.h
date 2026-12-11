// Immutable native query delivery. No guest context,command list or image data.
#pragma once
#include "native_visibility_report.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
namespace gpu {
// Ended queries whose results are not written yet. The console has no such limit; a title that issues more
// tests than this before the GPU finishes the oldest makes the next Begin wait for it. 128 made Brute Force
// (up to about 400 tests a frame) wait and submit to the GPU mid-frame.
inline constexpr unsigned kVisibilityReportCapacity=1024;
inline bool NativeVisibilityDeliveryEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_VISIBILITY_DELIVERY");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_VISIBILITY_DELIVERY must be0or1");}();return enabled;
}
struct VisibilityResultPoll {virtual ~VisibilityResultPoll()=default;virtual void TryComplete()noexcept=0;};
class VisibilityResultBinding;
class VisibilityResultState {
    friend class VisibilityResultBinding;
    // Pending,writer,ready,failed. Data/error become immutable before notification.
    std::atomic<unsigned>phase_{0};VisibilityResult value_{};std::exception_ptr error_;
    std::atomic<std::weak_ptr<VisibilityResultPoll>>poller_;
public:
    virtual ~VisibilityResultState()=default;
    bool Pending()const{return phase_.load(std::memory_order_acquire)==0;}
    void Attach(std::shared_ptr<VisibilityResultPoll>poller){
        if(!poller||!Pending())throw std::invalid_argument("Visibility result owner reused");
        // An expired weak owner is still a binding. Claim only the original
        // empty value,without adding per-result storage or admitting two owners.
        std::weak_ptr<VisibilityResultPoll>expected;
        if(!poller_.compare_exchange_strong(expected,std::weak_ptr<VisibilityResultPoll>(poller),
            std::memory_order_acq_rel,std::memory_order_acquire))throw std::invalid_argument("Visibility result owner reused");
    }
    virtual bool Publish(VisibilityResult value)noexcept{
        unsigned expected=0;if(!phase_.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return false;
        value_=value;phase_.store(2,std::memory_order_release);phase_.notify_all();return true;
    }
    virtual bool Fail(std::exception_ptr error={})noexcept{
        unsigned expected=0;if(!phase_.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return false;
        error_=error;phase_.store(3,std::memory_order_release);phase_.notify_all();return true;
    }
    virtual std::optional<VisibilityResult>Read(){
        auto phase=phase_.load(std::memory_order_acquire);
        if(phase<2){if(auto poll=poller_.load(std::memory_order_acquire).lock())poll->TryComplete();phase=phase_.load(std::memory_order_acquire);}
        if(phase==3){if(error_)std::rethrow_exception(error_);throw std::runtime_error("Native visibility delivery failed");}
        if(phase==2)return value_;return {};
    }
    virtual VisibilityResult Wait(){
        for(;;){if(auto value=Read())return *value;const auto phase=phase_.load(std::memory_order_acquire);if(phase<2)phase_.wait(phase,std::memory_order_acquire);}
    }
};

// Reserve the existing weak binding slot BEFORE queuing End. One move-only
// token transfers that reservation to the real native poller. Dropping an
// unbound token fails its promise; duplicate claims never cancel the first.
class VisibilityResultBinding final {
    std::shared_ptr<VisibilityResultState>result_;
    struct Reserved final:VisibilityResultPoll {void TryComplete()noexcept override{}};
    static std::shared_ptr<VisibilityResultPoll>Reservation(){
        static const auto reservation=std::make_shared<Reserved>();return reservation;
    }
    explicit VisibilityResultBinding(std::shared_ptr<VisibilityResultState>result):result_(std::move(result)){}
public:
    VisibilityResultBinding()=default;
    VisibilityResultBinding(const VisibilityResultBinding&)=delete;
    VisibilityResultBinding&operator=(const VisibilityResultBinding&)=delete;
    VisibilityResultBinding(VisibilityResultBinding&&other)noexcept:result_(std::move(other.result_)){}
    VisibilityResultBinding&operator=(VisibilityResultBinding&&other)noexcept{
        if(this!=&other){Fail();result_=std::move(other.result_);}return *this;
    }
    ~VisibilityResultBinding(){Fail();}
    static VisibilityResultBinding Claim(std::shared_ptr<VisibilityResultState>result){
        if(!result||!result->Pending())throw std::invalid_argument("Native result is missing or no longer pending");
        std::weak_ptr<VisibilityResultPoll>expected;
        if(!result->poller_.compare_exchange_strong(expected,std::weak_ptr<VisibilityResultPoll>(Reservation()),
            std::memory_order_acq_rel,std::memory_order_acquire))throw std::invalid_argument("Native result already has an owner");
        return VisibilityResultBinding(std::move(result));
    }
    explicit operator bool()const noexcept{return bool(result_);}
    const std::shared_ptr<VisibilityResultState>&Result()const noexcept{return result_;}
    void Attach(std::shared_ptr<VisibilityResultPoll>poller){
        if(!result_||!poller||!result_->Pending())throw std::invalid_argument("Invalid reserved native result");
        std::weak_ptr<VisibilityResultPoll>expected=Reservation();
        if(!result_->poller_.compare_exchange_strong(expected,std::weak_ptr<VisibilityResultPoll>(poller),
            std::memory_order_acq_rel,std::memory_order_acquire))throw std::invalid_argument("Native result reservation changed");
        result_.reset(); // The actual native job now owns result delivery.
    }
    void Fail(std::exception_ptr error={})noexcept{
        auto result=std::move(result_);if(result)result->Fail(error);
    }
};
}
