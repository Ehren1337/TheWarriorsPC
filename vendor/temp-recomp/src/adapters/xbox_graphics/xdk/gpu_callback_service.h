// Bind the shared dispatcher to the managed guest thread and guest call ABI.
#pragma once

#include "core/diag.h"
#include "kernel/kernel.h"
#include "../../../../src/render/gpu_callback_dispatch.h"

namespace d3d::callback_service {

namespace dispatch = temp_recomp::gpu_callback_dispatch;
using Delivery = temp_recomp::CompletionDelivery;
using DeliveryScope = temp_recomp::CompletionDeliveryScope;
inline auto CurrentDelivery() { return temp_recomp::CurrentCompletionDelivery(); }
using dispatch::BeginRetirement;
using dispatch::Enabled;
using dispatch::FinishRetirement;

struct GuestCallbackHost {
    template<class Run>
    static std::shared_future<void> Start(Run run) {
        return kernel::StartManagedHostThread("GPU callbacks", [run = std::move(run)](X86Context& ctx) {
            run([&ctx](const dispatch::Request& request, uint64_t ticket) {
                if (diag::Perf()) {
                    const auto delivered = dispatch::delivered.load();
                    if (delivered < 4 || delivered % 60 == 0)
                        LOGR("native callback delivery: function %08X context %08X flags %u ticket %llu",
                             request.function, request.context, request.flags,
                             static_cast<unsigned long long>(ticket));
                }
                kernel::CallGuest(ctx, request.function, {request.context});
            });
        });
    }
    [[noreturn]] static void Fail(const char* message, const char* detail = nullptr) {
        if (detail) LOGE("%s: %s", message, detail);
        else LOGE("%s", message);
        kernel::Shutdown(1);
    }
    static void ReportStart(size_t queue_bytes) {
        LOGR("native GPU callbacks: asynchronous dispatcher,256 fixed slots,%zu queue bytes;independent guest stack/TLS;actual GPU completion and callback-return boundary required", queue_bytes);
    }
    static void ReportWorkerFailure(const char* detail) {
        LOGE("native GPU callback worker failed: %s", detail);
    }
    static void ReportStop(uint64_t enqueued, uint64_t delivered, bool joined) {
        LOGR("native GPU callbacks: enqueued %llu delivered %llu dispatcher_stopped %u",
             static_cast<unsigned long long>(enqueued), static_cast<unsigned long long>(delivered),
             static_cast<unsigned>(joined));
        if (!joined) LOGE("native GPU callback dispatcher did not stop before process-exit deadline");
    }
};

inline void Insert(gpu::Backend& backend, uint32_t flags, uint32_t function, uint32_t context) {
    dispatch::Insert<GuestCallbackHost>(backend, flags, function, context);
}

inline void Stop() { dispatch::Stop<GuestCallbackHost>(); }

} // namespace d3d::callback_service
