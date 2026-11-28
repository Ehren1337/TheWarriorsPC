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
// Moved from the project's modified XboxXBERecomp kernel/queue_poll.cpp.
#include "kernel_queue_progress.h"

#include "core/guest_execution_scope.h"
#include "core/log.h"
#include "core/profile.h"
#include "cpu/x86_context.h"
#include "critical_progress.h"
#include "fade_poll_shape.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#include "guest_worker_scope.h"
#include "idle_queue_wait.h"
#include "kernel_object_services.h"
#include "kernel_thread.h"
#include "queue_poll_shape.h"
#include "stream_poll_shape.h"
#include "xbe_kernel_image.h"
#include "xbe_poll_reader.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace kernel {
namespace {
temp_recomp::CriticalProgress progress,stream_progress;
bool StreamEnabled(){
    static const bool enabled=[] {
        const char* raw=std::getenv("TEMP_RECOMP_STREAM_NOTIFY");std::string_view v=raw?raw:"";
        if(v=="0"||v=="reference")return false;
        if(v.empty()||v=="1"||v=="required")return true;
        throw std::invalid_argument("Invalid TEMP_RECOMP_STREAM_NOTIFY policy");
    }();return enabled;
}
bool Enabled(){
    static const bool enabled=[] {
        const char* raw=std::getenv("TEMP_RECOMP_QUEUE_NOTIFY");std::string_view v=raw?raw:"";
        if(v=="0"||v=="reference")return false;
        if(v.empty()||v=="1"||v=="required")return true;
        throw std::invalid_argument("Invalid TEMP_RECOMP_QUEUE_NOTIFY policy");
    }();return enabled;
}
bool GuestRange(uint32_t at,uint32_t bytes){
    if(!at||!bytes||uint64_t(at)+bytes>uint64_t(UINT32_MAX)+1)return false;
    for(uint64_t page=at&~uint64_t(mem::kPage-1),end=uint64_t(at)+bytes;page<end;page+=mem::kPage)
        if(!mem::IsCommitted(uint32_t(page)))return false;
    return true;
}
using Reader = temp_recomp::XbePollReader;
struct Cached {uint32_t caller=0;std::optional<temp_recomp::QueuePollShape> shape;};
std::mutex cache_mutex;
std::array<Cached,64> cache{};
const xbe::RuntimeImage* cache_image=nullptr;const uint8_t* cache_data=nullptr;
size_t cache_count=0;
std::optional<temp_recomp::QueuePollShape> Shape(uint32_t caller){
    std::lock_guard lock(cache_mutex);
    if(!g_image)return {};
    if(cache_image!=g_image||cache_data!=g_image->RawIdentity()){cache_image=g_image;cache_data=g_image->RawIdentity();cache_count=0;}
    for(size_t i=0;i<cache_count;++i)if(cache[i].caller==caller)return cache[i].shape;
    Reader reader{*g_image};auto shape=temp_recomp::RecognizeQueuePoll(caller,reader);
    if(cache_count<cache.size())cache[cache_count++]={caller,shape};
    return shape;
}
struct StreamCached {uint32_t caller=0;std::optional<temp_recomp::StreamPollShape> shape;};
std::array<StreamCached,64> stream_cache{};
std::array<std::pair<uint32_t,bool>,64> publication_cache{};
size_t stream_count=0,publication_count=0;
const xbe::RuntimeImage* stream_image=nullptr;const uint8_t* stream_data=nullptr;
void ResetStreamCache(){
    if(stream_image!=g_image||stream_data!=g_image->RawIdentity()){
        stream_image=g_image;stream_data=g_image->RawIdentity();stream_count=publication_count=0;
    }
}
std::optional<temp_recomp::StreamPollShape> StreamShape(uint32_t caller){
    std::lock_guard lock(cache_mutex);if(!g_image)return {};ResetStreamCache();
    for(size_t i=0;i<stream_count;++i)if(stream_cache[i].caller==caller)return stream_cache[i].shape;
    Reader reader{*g_image};auto shape=temp_recomp::RecognizeStreamPoll(caller,reader);
    if(stream_count<stream_cache.size())stream_cache[stream_count++]={caller,shape};return shape;
}
bool PublicationShape(uint32_t routine){
    std::lock_guard lock(cache_mutex);if(!g_image)return false;ResetStreamCache();
    for(size_t i=0;i<publication_count;++i)if(publication_cache[i].first==routine)return publication_cache[i].second;
    Reader reader{*g_image};bool valid=temp_recomp::RecognizeStreamPublication(routine,reader);
    if(publication_count<publication_cache.size())publication_cache[publication_count++]={routine,valid};return valid;
}
struct CriticalGuard {
    uint32_t critical;~CriticalGuard(){QueuePollLeave(critical);}
};

struct IdleQueueHost {
    using Park = guest_execution::Park;
    using Guard = CriticalGuard;

    static bool ValidRange(uint32_t address, uint32_t bytes) { return GuestRange(address, bytes); }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static bool IsEvent(uint32_t handle) {
        const auto event = FromHandle(handle);
        return event && event->type == ObjType::Event;
    }
    static bool TryEnter(uint32_t critical) { return QueuePollTryEnter(critical); }
    static void Suspend() { SuspendPoint(); }
};

struct FadeWorker {
    const xbe::RuntimeImage* image;
    uint64_t id;
    uint32_t device;
    uint32_t critical;
    temp_recomp::FadeWorkerShape shape;
    bool released = false;
};

std::mutex fade_mutex;
std::vector<FadeWorker*> fade_workers;
uint64_t fade_next_id = 0;
thread_local std::optional<FadeWorker> fade_worker;

enum class FadeWaitPolicy { Reference, Indexed, Experimental };

FadeWaitPolicy FadeWaitMode() {
    static const auto policy = [] {
        const char* value = std::getenv("TEMP_RECOMP_FADE_NOTIFY");
        if (!value || !*value) return FadeWaitPolicy::Indexed;
        if (std::string_view(value) == "1") return FadeWaitPolicy::Experimental;
        return FadeWaitPolicy::Reference;
    }();
    return policy;
}

bool FadeWaitEnabled() {
    return FadeWaitMode() != FadeWaitPolicy::Reference;
}

std::optional<uint32_t> FadeWord(uint32_t address, uint32_t offset = 0) {
    if (!address || (address & 3) || (offset & 3) || address > UINT32_MAX - offset ||
        !GuestRange(address + offset, 4))
        return {};
    return R32(address + offset);
}

void ObserveFadeRelease(const X86Context& ctx, uint32_t critical) {
    if (!fade_worker || fade_worker->released || critical != fade_worker->critical ||
        FadeWord(ctx.esp) != fade_worker->shape.release_return)
        return;
    std::lock_guard lock(fade_mutex);
    fade_worker->released = true;
}

struct FadeChannel {
    uint32_t object;
    uint32_t table;
    uint32_t request;
    uint32_t attach;
    uint32_t device_slot;
};

std::optional<uint32_t> FadeObject(const temp_recomp::FadePollShape& shape) {
    if (shape.selector_slot && FadeWord(shape.selector_slot) != shape.selector_target)
        return {};
    const auto root = FadeWord(shape.root_slot);
    const auto manager = root ? FadeWord(*root, shape.manager_offset) : std::nullopt;
    return manager ? FadeWord(*manager, shape.channel_offset) : std::nullopt;
}

bool FadeWorkerOwns(const FadeWorker& worker, uint32_t object) {
    const auto begin = FadeWord(worker.device, worker.shape.begin_offset);
    const auto end = FadeWord(worker.device, worker.shape.end_offset);
    if (!begin || !end || !*begin || (*begin & 3) || (*end & 3) || *end <= *begin ||
        *end - *begin > 512 * sizeof(uint32_t) || !GuestRange(*begin, *end - *begin))
        return false;
    for (uint32_t address = *begin; address < *end; address += sizeof(uint32_t))
        if (R32(address) == object) return true;
    return false;
}

std::optional<FadeChannel> BindFadeChannel(const FadeWorker& worker, const temp_recomp::FadePollShape& shape,
                                           Reader& reader) {
    const auto object = FadeObject(shape);
    if (!object || !FadeWorkerOwns(worker, *object))
        return {};
    const auto table = FadeWord(*object);
    const auto request = table ? FadeWord(*table, 8) : std::nullopt;
    const auto attach = table ? FadeWord(*table, 24) : std::nullopt;
    if (!request || !attach)
        return {};
    const auto slot = temp_recomp::RecognizeFadeDevice(*request, *attach, worker.shape, reader);
    if (!slot || FadeWord(*slot) != worker.device)
        return {};
    return FadeChannel{*object, *table, *request, *attach, *slot};
}

bool TryFadePollingDelay(X86Context& ctx, int64_t deadline_ns) {
    if (!FadeWaitEnabled() || !g_image || !GuestRange(ctx.esp, 60))
        return false;
    Reader reader{*g_image};
    const uint32_t caller = R32(ctx.ebp + 16);
    const bool experimental = FadeWaitMode() == FadeWaitPolicy::Experimental;
    const auto shape = temp_recomp::RecognizeFadePoll(caller, R32(ctx.ebp + 28), reader, experimental);
    if (!shape || R32(ctx.esp) != shape->kernel_return || R32(ctx.ebp + 4) != shape->sleep_return ||
        R32(ctx.ebp + 8) != 100 || R32(ctx.ebp + 12) != 0 || R32(ctx.ebp + 20) != 100)
        return false;

    struct Bound {
        uint64_t worker_id;
        uint32_t critical;
        std::optional<FadeChannel> channel;
    };
    const auto eligible_worker = [&](const FadeWorker& worker) {
        return worker.image == g_image && worker.released &&
            worker.shape.status_offset == shape->status_offset && GuestRange(worker.critical, 28);
    };
    std::optional<Bound> bound;
    {
        std::lock_guard workers(fade_mutex);
        std::optional<Bound> busy;
        unsigned eligible_count = 0;
        for (auto* worker : fade_workers) {
            if (!eligible_worker(*worker))
                continue;
            ++eligible_count;
            if (!QueuePollTryEnter(worker->critical)) {
                busy = Bound{worker->id, worker->critical, std::nullopt};
                continue;
            }
            CriticalGuard guard{worker->critical};
            if (R32(worker->critical + 0x14) != 1)
                continue;
            if (const auto channel = BindFadeChannel(*worker, *shape, reader)) {
                if (bound) return false; // Ambiguous ownership retains the original wait.
                bound = Bound{worker->id, worker->critical, *channel};
            }
        }
        // A single busy worker can trigger a retry after releasing its lock.
        // This reserves a notification key before reading any channel data.
        if (!bound && eligible_count == 1) bound = busy;
    }
    if (!bound)
        return false;

    TEMP_XBE_ZONE("Native audio fade completion wait");
    const bool ready = progress.Wait<guest_execution::Park>(
        bound->critical, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)), [&] {
            std::unique_lock workers(fade_mutex, std::try_to_lock);
            if (!workers.owns_lock())
                return false;
            const auto found = std::find_if(fade_workers.begin(), fade_workers.end(),
                [&](const FadeWorker* worker) {
                    return worker->id == bound->worker_id && worker->critical == bound->critical;
                });
            if (found == fade_workers.end() || !eligible_worker(**found) ||
                !QueuePollTryEnter(bound->critical))
                return false;
            CriticalGuard guard{bound->critical};
            if (R32(bound->critical + 0x14) != 1)
                return false;
            if (!bound->channel) {
                const auto candidates = std::count_if(fade_workers.begin(), fade_workers.end(),
                    [&](const FadeWorker* worker) { return eligible_worker(*worker); });
                if (candidates != 1)
                    return false;
                bound->channel = BindFadeChannel(**found, *shape, reader);
                if (!bound->channel)
                    return false;
            }
            const auto& channel = *bound->channel;
            const uint64_t status = uint64_t(channel.object) + shape->status_offset;
            return FadeWord(channel.device_slot) == (*found)->device &&
                FadeObject(*shape) == channel.object &&
                FadeWorkerOwns(**found, channel.object) &&
                FadeWord(channel.object) == channel.table &&
                FadeWord(channel.table, 8) == channel.request &&
                FadeWord(channel.table, 24) == channel.attach &&
                status <= UINT32_MAX && GuestRange(uint32_t(status), 1) && G<uint8_t>(uint32_t(status)) == 0;
        });
#ifdef TEMP_RECOMP_TRACY
    ZoneValue((uint64_t(caller) << 32) | (ready ? 1u : 0u));
#endif
    if (ready) {
        static thread_local bool reported = false;
        if (!reported) {
            reported = true;
            LOGR("native audio fade wait: observed completion under the original worker lock");
        }
    }
    // The original game continuation and its status checks still execute.
    return true;
}

bool TryStreamPollingDelay(X86Context& ctx,int64_t interval,bool alertable,int64_t deadline_ns){
    if(interval!=-10000||alertable||!StreamEnabled())return false;
    if(ctx.ebp<28||ctx.esp!=ctx.ebp-28||ctx.esi!=ctx.ebp-8||!GuestRange(ctx.esp,52))return false;
    const uint32_t caller=R32(ctx.ebp+16);auto shape=StreamShape(caller);if(!shape)return false;
    if(R32(ctx.esp)!=shape->kernel_return||R32(ctx.ebp+4)!=shape->sleep_return||R32(ctx.ebp+8)!=1||R32(ctx.ebp+12)!=0||R32(ctx.ebp+20)!=1)
        throw std::runtime_error("Recognized stream poll violated original Sleep frame");
    const uint32_t owner=R32(ctx.ebp-12);
    if((owner&3)||!GuestRange(owner,0x64))throw std::runtime_error("Recognized stream poll owner is invalid");
    uint32_t key=0;
    {
        // Same owner guard as the original probe; never retain a task pointer.
        if(!QueuePollTryEnter(owner+0x10))return false;
        CriticalGuard guard{owner+0x10};
        if(R32(owner+0x60)){
            const uint32_t job=R32(owner+0x60);
            if((job&3)||!GuestRange(job,0x54))throw std::runtime_error("Recognized stream task is invalid");
            key=mem::PhysicalFromVirtualInline(job+0x10);
        }
    }
    if(!key)return false;
    TEMP_XBE_ZONE("Native stream completion wait");
    const bool notified=stream_progress.WaitForNotice<guest_execution::Park>(
        key,std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)));
#ifdef TEMP_RECOMP_TRACY
    ZoneValue((uint64_t(caller)<<32)|(notified?1u:0u));
#else
    (void)notified;
#endif
    // The original pump and full readiness/error probe still run after return.
    return true;
}
} // namespace

namespace {
bool EnterFadeWorker(uint32_t entry, uint32_t device) {
    if (!FadeWaitEnabled() || !g_image || fade_worker || !device || (device & 3))
        return false;
    Reader reader{*g_image};
    const auto shape = temp_recomp::RecognizeFadeWorker(entry, reader);
    if (!shape || device > UINT32_MAX - shape->critical_offset)
        return false;
    std::lock_guard lock(fade_mutex);
    fade_worker = FadeWorker{g_image, ++fade_next_id, device, device + shape->critical_offset, *shape};
    try {
        fade_workers.push_back(&*fade_worker);
        return true;
    } catch (...) {
        fade_worker.reset(); // Retain the original worker on allocation failure.
        return false;
    }
}

void LeaveFadeWorker() {
    if (!fade_worker)
        return;
    std::lock_guard lock(fade_mutex);
    std::erase(fade_workers, &*fade_worker);
    fade_worker.reset();
}

constexpr temp_recomp::GuestWorkerHooks kFadeWorkerHooks{EnterFadeWorker, LeaveFadeWorker};
[[maybe_unused]] const bool fade_hooks_bound = [] {
    temp_recomp::GuestWorkerScope::Bind(kFadeWorkerHooks);
    return true;
}();
} // namespace

uint32_t StreamCompletionKey(uint32_t routine,uint32_t context){
    if(!StreamEnabled()||!PublicationShape(routine))return 0;
    if((context&3)||!GuestRange(context,20))throw std::runtime_error("Recognized completion context is invalid");
    const uint32_t job=R32(context+16);
    if((job&3)||!GuestRange(job,0x54))throw std::runtime_error("Recognized completion task is invalid");
    return mem::PhysicalFromVirtualInline(job+16);
}
void NotifyStreamCompletion(uint32_t key){if(key)stream_progress.Notify(key);}
void NotifyQueueCriticalProgress(uint32_t critical){progress.Notify(critical);}
bool TryIdleQueueWait(X86Context& ctx, uint32_t critical) {
    if (FadeWaitEnabled()) ObserveFadeRelease(ctx, critical);
    if (!temp_recomp::NativeIdleQueueWaitEnabled()) return false;
    return temp_recomp::TryNativeIdleQueueWait<IdleQueueHost>(ctx.esp, ctx.ebp, critical, g_image, progress);
}
bool TryQueuePollingDelay(X86Context& ctx,int64_t interval,bool alertable,int64_t deadline_ns){
    if(interval==-10000)return TryStreamPollingDelay(ctx,interval,alertable,deadline_ns);
    if(interval!=-1000000||alertable||(!Enabled()&&!FadeWaitEnabled()))return false;
    // The matched Sleep/SleepEx wrappers preserve the queue owner's ESI here.
    // Do not walk arbitrary frames, read unchecked stack memory or guess a caller.
    if(ctx.ebp<28||ctx.esp!=ctx.ebp-28||ctx.esi!=ctx.ebp-8||!GuestRange(ctx.esp,52))return false;
    const uint32_t caller=R32(ctx.ebp+16);auto shape=Enabled()?Shape(caller):std::nullopt;
    if(!shape)return TryFadePollingDelay(ctx, deadline_ns);
    if(R32(ctx.esp)!=shape->kernel_return||R32(ctx.ebp+4)!=shape->sleep_return||R32(ctx.ebp+8)!=100||R32(ctx.ebp+12)!=0||R32(ctx.ebp+20)!=100)
        throw std::runtime_error("Recognized queue poll violated original Sleep frame");
    const uint32_t owner=R32(ctx.ebp-12);
    if(!owner||(owner&3)||uint64_t(owner)+shape->event_offset+4>UINT32_MAX||!GuestRange(owner+shape->critical_offset,shape->event_offset+4-shape->critical_offset))
        throw std::runtime_error("Recognized queue poll owner is unmapped or misaligned");
    const uint32_t critical=owner+shape->critical_offset;
    TEMP_XBE_ZONE("Native critical queue completion wait");
    const bool ready=progress.Wait<guest_execution::Park>(critical,std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)),[&]{
        if(!QueuePollTryEnter(critical))return false;
        CriticalGuard guard{critical};
        if(R32(critical+0x14)!=1)throw std::runtime_error("Recognized queue poll retained recursive ownership");
        const uint32_t begin=R32(owner+shape->begin_offset),end=R32(owner+shape->end_offset);
        if(!begin)return true; // The original loop exits before reading a null vector's end.
        if((begin&3)||(end&3)||end<begin||uint64_t(end)-begin>16u*1024*1024||(end-begin)%16)
            throw std::runtime_error("Recognized queue poll vector is invalid");
        return begin==end;
    });
#ifdef TEMP_RECOMP_TRACY
    ZoneValue((uint64_t(caller)<<32)|(ready?1u:0u));
#else
    (void)ready;
#endif
    return true;
}
} // namespace kernel
