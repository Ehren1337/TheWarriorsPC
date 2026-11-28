// One synchronous result published before an ordered worker marks its batch done.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace temp_recomp {

class OrderedQueueResult {
    uint64_t sequence_ = 0;
    uint64_t result_ = 0;

public:
    // Only the worker publishes. The caller serializes requests and reads
    // after the existing batch completion wait has synchronized with it.
    void Publish(uint64_t sequence, uint64_t result) noexcept {
        result_ = result;
        sequence_ = sequence;
    }

    uint64_t Read(uint64_t sequence) const {
        if (!sequence || sequence != sequence_)
            throw std::logic_error("Render worker completed without its requested result");
        return result_;
    }
};

// Result embedded in a caller-owned request. Publication and wait use the
// same queue mutex. The worker makes its final access before unlocking, so
// the caller can release the request as soon as the wait returns.
class SynchronousQueueResult {
    std::exception_ptr error_;
    bool finished_ = false;

public:
    void Publish(std::condition_variable& changed, std::exception_ptr error = {}) noexcept {
        error_ = std::move(error);
        finished_ = true;
        changed.notify_all();
    }

    void Wait(std::condition_variable& changed, std::unique_lock<std::mutex>& lock) const noexcept {
        changed.wait(lock, [&] { return finished_; });
    }

    void Rethrow() const {
        if (error_) std::rethrow_exception(error_);
    }
};

} // namespace temp_recomp
