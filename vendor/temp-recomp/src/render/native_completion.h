// Ordered native GPU completion. No guest addresses, callbacks, image buffers,
// or platform API belong in this queue. One dispatcher consumes payload values.
#pragma once
#include <array>
#include <condition_variable>
#include <functional>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace temp_recomp {
class CompletionSink {
public:
    virtual ~CompletionSink() = default;
    virtual bool Complete(uint64_t ticket, bool success) noexcept = 0;
    // Optional consumer acknowledgement. A GPU completion alone cannot release
    // an execution boundary whose host callback is still using shared state.
    virtual bool SupportsAcknowledgement() const noexcept { return false; }
    virtual bool Closed() const { return false; }
    virtual bool SupportsAcknowledgementPolling() const noexcept { return false; }
    // Empty means still pending;false means invalid,canceled or failed.
    virtual std::optional<bool> PollAcknowledged(uint64_t) const { throw std::logic_error("Completion sink cannot poll acknowledgement"); }
    virtual bool DeliveryInProgress(uint64_t) const { return false; }
    virtual bool SupportsAcknowledgementService() const noexcept { return false; }
    virtual void WakeAcknowledgementService() { throw std::logic_error("Completion sink cannot service requests"); }
    virtual bool WaitAcknowledgedServiced(uint64_t,const std::function<void()>&) { throw std::logic_error("Completion sink cannot service requests"); }
    virtual bool WaitAcknowledged(uint64_t) { throw std::logic_error("Completion sink has no delivery acknowledgement"); }
};

struct CompletionMarker {
    std::shared_ptr<CompletionSink> sink;
    uint64_t ticket = 0;
    void Validate() const {
        if (!sink || !ticket) throw std::invalid_argument("Invalid native completion marker");
    }
    bool Complete(bool success) const noexcept {
        return sink && ticket && sink->Complete(ticket, success);
    }
};

enum class CompletionOutcome : uint8_t { Ready, Failed, Closed };

// Payload is captured by value; borrowing a producer's stack/context is forbidden.
// Capacity is fixed, and reserve/full/closed failures do not mutate the queue.
// A failed GPU marker poisons the queue immediately; later work cannot be delivered.
template<class Payload, size_t Capacity>
class OrderedCompletion final : public CompletionSink {
    static_assert(Capacity > 0);
    static_assert(std::is_trivially_copyable_v<Payload> && std::is_default_constructible_v<Payload>);
    struct Entry { uint64_t ticket=0; Payload payload{}; bool ready=false; };
    std::array<Entry, Capacity> entries_{};
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    size_t head_=0, count_=0;
    uint64_t next_=1, last_popped_=0, last_acknowledged_=0, service_wake_=0;
    enum class State { Open, Draining, Retired, Failed, Closed } state_=State::Open;
    bool CanDeliver() const { return state_==State::Open || state_==State::Draining; }
    bool AcknowledgementsValid() const { return CanDeliver() || state_==State::Retired; }
    bool Available() const { return !CanDeliver() || (count_ && entries_[head_].ready); }
    bool ActiveDelivery(uint64_t ticket) const { return ticket>last_acknowledged_ && ticket<=last_popped_; }
    void RetireIfDrained() {
        if (state_==State::Draining && last_acknowledged_==next_-1) state_=State::Retired;
    }
    void Clear() { for (auto& entry:entries_) entry={}; count_=0; }
public:
    struct Delivery { CompletionOutcome outcome; Payload payload{}; uint64_t ticket=0; };
    std::optional<uint64_t> Reserve(Payload payload, uint64_t parent_delivery=0) {
        std::lock_guard lock(mutex_);
        // A callback that the renderer is already waiting for can enqueue
        // more work. External submissions cannot enter a draining generation.
        if (state_!=State::Open && !(state_==State::Draining && ActiveDelivery(parent_delivery))) return {};
        if (count_==Capacity || next_==std::numeric_limits<uint64_t>::max()) return {};
        auto& entry=entries_[(head_+count_)%Capacity];
        entry={next_++,payload,false}; ++count_;
        return entry.ticket;
    }
    bool Complete(uint64_t ticket, bool success) noexcept override {
        std::lock_guard lock(mutex_);
        if (!CanDeliver() || !ticket) return false;
        auto& entry=entries_[(ticket-1)%Capacity];
        if (entry.ticket!=ticket || entry.ready) return false;
        if (!success) { state_=State::Failed; Clear(); }
        else entry.ready=true;
        changed_.notify_all();
        return true;
    }
private:
    Delivery PopLocked() {
        if (!CanDeliver()) return {state_==State::Failed?CompletionOutcome::Failed:CompletionOutcome::Closed};
        auto& entry=entries_[head_];
        Delivery result{CompletionOutcome::Ready,entry.payload,entry.ticket};
        last_popped_=entry.ticket;entry={};head_=(head_+1)%Capacity;--count_;
        return result;
    }
public:
    Delivery WaitPop() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock,[&]{return Available();});
        return PopLocked();
    }
    std::optional<Delivery> TryPop() {
        std::lock_guard lock(mutex_);
        if (!Available()) return {};
        return PopLocked();
    }
    bool SupportsAcknowledgement() const noexcept override { return true; }
    // One ordered consumer acknowledges only after its work has returned.
    // Separate watermarks survive ring reuse, with no per-ticket allocation.
    bool Acknowledge(uint64_t ticket) noexcept {
        std::lock_guard lock(mutex_);
        if(!CanDeliver() || !ticket || ticket!=last_acknowledged_+1 || ticket>last_popped_)return false;
        last_acknowledged_=ticket;
        RetireIfDrained();
        changed_.notify_all();return true;
    }
    bool SupportsAcknowledgementService() const noexcept override { return true; }
    void WakeAcknowledgementService() override {
        std::lock_guard lock(mutex_);++service_wake_;changed_.notify_all();
    }
    bool WaitAcknowledgedServiced(uint64_t ticket,const std::function<void()>&service) override {
        std::unique_lock lock(mutex_);
        if(!ticket || ticket>=next_)return false;
        while(CanDeliver() && last_acknowledged_<ticket){
            const auto observed=service_wake_;
            lock.unlock();service();lock.lock();
            changed_.wait(lock,[&]{return !CanDeliver() || last_acknowledged_>=ticket || service_wake_!=observed;});
        }
        return AcknowledgementsValid() && last_acknowledged_>=ticket;
    }
    bool SupportsAcknowledgementPolling() const noexcept override { return true; }
    std::optional<bool> PollAcknowledged(uint64_t ticket) const override {
        std::lock_guard lock(mutex_);
        if(!ticket || ticket>=next_ || !AcknowledgementsValid())return false;
        if(last_acknowledged_>=ticket)return true;
        return {};
    }
    bool DeliveryInProgress(uint64_t ticket) const override {
        std::lock_guard lock(mutex_);
        return CanDeliver() && ActiveDelivery(ticket);
    }
    bool WaitAcknowledged(uint64_t ticket) override {
        std::unique_lock lock(mutex_);
        if(!ticket || ticket>=next_)return false;
        changed_.wait(lock,[&]{return !CanDeliver() || last_acknowledged_>=ticket;});
        return AcknowledgementsValid() && last_acknowledged_>=ticket;
    }
    // Unlike process cancellation, this retains all work and acknowledgements.
    // The dispatcher sees its terminal state only after the last callback returns.
    bool BeginRetirement() {
        std::lock_guard lock(mutex_);
        if (!AcknowledgementsValid()) return false;
        if (state_==State::Open) state_=State::Draining;
        RetireIfDrained();
        changed_.notify_all();
        return true;
    }
    void Close() noexcept {
        std::lock_guard lock(mutex_);
        if (CanDeliver()) {state_=State::Closed;Clear();}
        changed_.notify_all();
    }
    bool Closed() const override {std::lock_guard lock(mutex_);return state_==State::Closed || state_==State::Retired;}
    bool Retired() const {std::lock_guard lock(mutex_);return state_==State::Retired;}
    size_t Pending() const {std::lock_guard lock(mutex_);return count_;}
};
} // namespace temp_recomp
