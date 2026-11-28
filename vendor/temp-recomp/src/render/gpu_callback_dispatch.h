/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from runtime/xdk/gpu_callback_service.h.
#pragma once

#include "completion_delivery.h"
#include "native_graphics_backend.h"
#include "../runtime/shutdown_state.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>

namespace temp_recomp::gpu_callback_dispatch {

struct Request {
    uint32_t flags;
    uint32_t function;
    uint32_t context;
    gpu::Backend* backend;
};

using Queue = OrderedCompletion<Request, 256>;
inline std::mutex lifecycle;
inline std::shared_ptr<Queue> queue;
inline std::shared_future<void> worker;
inline bool stopped = false;
inline thread_local bool on_worker = false;
inline std::atomic<uint64_t> enqueued = 0;
inline std::atomic<uint64_t> delivered = 0;

inline bool Enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_ASYNC_GPU_CALLBACKS");
        if (!value || !*value || !std::strcmp(value, "0")) return false;
        if (!std::strcmp(value, "1")) return true;
        throw std::invalid_argument("TEMP_RECOMP_ASYNC_GPU_CALLBACKS must be 0 or 1");
    }();
    return enabled;
}

template<class Host, class Invoke>
void Run(const std::shared_ptr<Queue>& pending, Invoke&& invoke) {
    struct WorkerScope {
        WorkerScope() { on_worker = true; }
        ~WorkerScope() { on_worker = false; }
    } scope;
    try {
        for (;;) {
            auto next = pending->WaitPop();
            if (next.outcome == CompletionOutcome::Closed) break;
            if (next.outcome != CompletionOutcome::Ready)
                throw std::runtime_error("Native GPU callback completion failed");
            if (!next.payload.backend)
                throw std::runtime_error("Native callback lost its backend owner");
            {
                CompletionDeliveryScope delivery(*next.payload.backend, {pending, next.ticket});
                invoke(next.payload, next.ticket);
            }
            ++delivered;
            if (!pending->Acknowledge(next.ticket)) {
                if (pending->Closed()) break;
                throw std::runtime_error("Native GPU callback acknowledgement failed");
            }
        }
    } catch (const ShutdownCancellation&) {
        if (!ShutdownRequested()) Host::Fail("unexpected native GPU callback cancellation");
    } catch (const std::exception& error) {
        Host::Fail("native GPU callback dispatcher failed", error.what());
    } catch (...) {
        Host::Fail("native GPU callback dispatcher failed");
    }
}

template<class Host>
std::shared_ptr<Queue> Ensure() {
    std::lock_guard lock(lifecycle);
    if (stopped) {
        if (ShutdownRequested()) throw ShutdownCancellation{};
        throw std::runtime_error("Native GPU callback dispatcher is stopped");
    }
    if (!queue) {
        auto pending = std::make_shared<Queue>();
        auto future = Host::Start([pending](auto&& invoke) { Run<Host>(pending, invoke); });
        queue = std::move(pending);
        worker = std::move(future);
        Host::ReportStart(sizeof(Queue));
    }
    return queue;
}

template<class Host>
void Insert(gpu::Backend& backend, uint32_t flags, uint32_t function, uint32_t context) {
    if (flags > 1 || !function) throw std::invalid_argument("Invalid native GPU callback");
    if (!backend.AsyncCompletionMarkers() || !backend.SupportsCompletionBoundaries())
        throw std::logic_error("Asynchronous native GPU callback boundaries unavailable");
    auto pending = Ensure<Host>();
    const auto* delivery = CurrentCompletionDelivery();
    const auto parent = delivery && delivery->backend == &backend && delivery->marker.sink == pending
        ? delivery->marker.ticket : 0;
    auto ticket = pending->Reserve({flags, function, context, &backend}, parent);
    if (!ticket) {
        if (pending->Closed() && ShutdownRequested()) throw ShutdownCancellation{};
        throw std::runtime_error("Native GPU callback queue full or stopped");
    }
    try {
        backend.QueueCompletionBoundary({pending, *ticket});
        ++enqueued;
    } catch (...) {
        pending->Complete(*ticket, false);
        throw;
    }
}

struct Retirement {
    std::shared_ptr<Queue> retiring;
    std::shared_future<void> finished;
};

inline Retirement BeginRetirement() {
    std::lock_guard lock(lifecycle);
    if (ShutdownRequested()) throw ShutdownCancellation{};
    if (stopped) throw std::runtime_error("Native GPU callback dispatcher is stopped");
    if (!queue) return {};
    if (!queue->BeginRetirement())
        throw std::runtime_error("Native GPU callback dispatcher could not retire");
    return {queue, worker};
}

// Release the graphics producer lock before joining. An in-flight callback
// may still use that lock or queue follow-up work for the same backend.
inline void FinishRetirement(const Retirement& retirement) {
    if (!retirement.retiring) return;
    if (on_worker) throw std::logic_error("A callback cannot join its own dispatcher");
    retirement.finished.get();
    std::lock_guard lock(lifecycle);
    if (ShutdownRequested()) throw ShutdownCancellation{};
    if (stopped || queue != retirement.retiring || !queue->Retired())
        throw std::runtime_error("Native GPU callback dispatcher did not retire cleanly");
    queue.reset();
    worker = {};
}

template<class Host>
void Stop() {
    std::shared_future<void> future;
    std::shared_ptr<Queue> pending;
    {
        std::lock_guard lock(lifecycle);
        stopped = true;
        pending = queue;
        future = worker;
    }
    if (!pending) return;
    pending->Close();
    if (on_worker) return;
    bool joined = !future.valid();
    if (future.valid() && future.wait_for(std::chrono::seconds(2)) == std::future_status::ready) {
        joined = true;
        try {
            future.get();
        } catch (const std::exception& error) {
            Host::ReportWorkerFailure(error.what());
        }
    }
    Host::ReportStop(enqueued.load(), delivered.load(), joined);
}

} // namespace temp_recomp::gpu_callback_dispatch
