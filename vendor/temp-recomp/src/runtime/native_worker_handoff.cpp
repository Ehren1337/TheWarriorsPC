#include "native_worker_handoff.h"
#include <mutex>
#include <condition_variable>
#include <thread>
#include <new>
#include <chrono>
namespace {
struct Request {TempWorkerCallback callback;void *context;uint64_t value;bool done=false,running=false;};
struct Channel {
    std::mutex mutex;
    std::condition_variable changed;
    std::thread::id owner;
    void (*wake)(void *)=nullptr;
    void *wake_context=nullptr;
    Request *request=nullptr;
    unsigned callers=0;
    bool bound=false;
};
/* Kernel's existing worker is process-long. Construct in raw static storage
 * without a destructor that could race that worker during CRT shutdown. */
alignas(Channel) unsigned char channel_storage[sizeof(Channel)];
Channel &channel=*new(channel_storage) Channel();
}
extern "C" int temp_worker_handoff_bind(void (*wake)(void *),void *context) {
    if(!wake&&context)return 0;
    std::lock_guard<std::mutex> lock(channel.mutex);
    if(channel.bound||channel.callers||channel.request)return 0;
    channel.owner=std::this_thread::get_id();channel.wake=wake;
    channel.wake_context=context;channel.bound=true;return 1;
}
extern "C" int temp_worker_handoff_unbind(void) {
    std::lock_guard<std::mutex> lock(channel.mutex);
    if(!channel.bound||channel.owner!=std::this_thread::get_id()||channel.callers||channel.request)return 0;
    channel.bound=false;channel.owner={};channel.wake=nullptr;channel.wake_context=nullptr;
    channel.changed.notify_all();return 1;
}
extern "C" int temp_worker_handoff_ready(void) {
    std::lock_guard<std::mutex> lock(channel.mutex);return channel.bound;
}
extern "C" int temp_worker_handoff_dispatch_serviced(TempWorkerCallback callback,void *context,uint64_t value,
    void (*service)(void *),void *service_context) {
    if(!callback||(!service&&service_context))return 0;
    std::unique_lock<std::mutex> lock(channel.mutex);
    if(!channel.bound||channel.owner==std::this_thread::get_id())return 0;
    /* Include callers waiting for the slot and those not yet returned. This
     * prevents unbind from invalidating a copied wake context in that window. */
    ++channel.callers;
    auto wait=[&](auto predicate){
        while(!predicate()) {
            if(!service)channel.changed.wait(lock);
            else if(channel.changed.wait_for(lock,std::chrono::milliseconds(1))==std::cv_status::timeout&&!predicate()){
                lock.unlock();service(service_context);lock.lock();
            }
        }
    };
    wait([]{return !channel.request;});
    Request request{callback,context,value};channel.request=&request;
    auto wake=channel.wake;void *wake_context=channel.wake_context;
    lock.unlock();if(wake)wake(wake_context);lock.lock();
    wait([&]{return request.done;});
    --channel.callers;channel.changed.notify_all();return 1;
}
extern "C" int temp_worker_handoff_dispatch(TempWorkerCallback callback,void *context,uint64_t value) {
    return temp_worker_handoff_dispatch_serviced(callback,context,value,nullptr,nullptr);
}
extern "C" int temp_worker_handoff_pump(void) {
    std::unique_lock<std::mutex> lock(channel.mutex);
    if(!channel.bound||channel.owner!=std::this_thread::get_id()||!channel.request||channel.request->running)return 0;
    Request *request=channel.request;request->running=true;
    lock.unlock();request->callback(request->context,request->value);lock.lock();
    request->done=true;channel.request=nullptr;channel.changed.notify_all();return 1;
}
extern "C" uint32_t temp_worker_handoff_storage_bytes(void){return sizeof(channel_storage)+sizeof(void *);}
