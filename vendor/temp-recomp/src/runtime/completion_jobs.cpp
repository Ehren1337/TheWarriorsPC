#include "completion_jobs.h"
#include "completion.h"
#include <mutex>
#include <limits>
namespace {
struct Slot {TempCompletionRequest32 request={};uint64_t generation=0;uint32_t state=0;};
Slot slots[TEMP_COMPLETION_JOB_SLOTS];
std::mutex guard;
uint32_t pending;
constexpr uint64_t max_generation=std::numeric_limits<uint64_t>::max()>>8;
Slot *find(uint64_t ticket) {
    unsigned index=(unsigned)(ticket&255u);
    if(!index || index>TEMP_COMPLETION_JOB_SLOTS || !(ticket>>8))return nullptr;
    Slot &s=slots[index-1];return s.state && s.generation==(ticket>>8)?&s:nullptr;
}
void retire(Slot &s){s.request={};s.state=0;--pending;}
}
static uint64_t enqueue(const TempCompletionRequest32 *r) {
    std::lock_guard<std::mutex> lock(guard);
    for(unsigned i=0;i<TEMP_COMPLETION_JOB_SLOTS;++i){Slot &s=slots[i];
        if(s.state || s.generation==max_generation)continue;
        s.request=*r;++s.generation;s.state=1;++pending;
        return (s.generation<<8)|(i+1);
    }return 0;
}
extern "C" uint64_t temp_completion_enqueue32(const TempCompletionRequest32 *r) {
    if(!r || !r->destination || ((uintptr_t)r->destination&3u) ||
       (!r->before_signal && (r->context || r->observer_value)))return 0;
    return enqueue(r);
}
extern "C" uint64_t temp_completion_enqueue_callback(void (*callback)(void *,uint64_t),
    void *context,uint64_t value) {
    if(!callback)return 0;
    TempCompletionRequest32 request={nullptr,callback,context,value,0};
    return enqueue(&request);
}
static int execute32(uint64_t ticket,int (*finish)(void *),
    int (*finish_request)(void *,const TempCompletionRequest32 *),void *context) {
    if(!finish && !finish_request)return 0;
    TempCompletionRequest32 request;
    {std::lock_guard<std::mutex> lock(guard);Slot *s=find(ticket);
     if(!s || s->state!=1)return 0;s->state=2;request=s->request;}
    int success=(finish_request?finish_request(context,&request):finish(context))!=0;
    if(success){
        if(request.before_signal)request.before_signal(request.context,request.observer_value);
        if(request.destination)success=temp_completion_signal32(request.destination,request.completed);
    }
    {std::lock_guard<std::mutex> lock(guard);Slot *s=find(ticket);retire(*s);}
    return success;
}
extern "C" int temp_completion_execute32(uint64_t ticket,int (*finish)(void *),void *context) {
    return execute32(ticket,finish,nullptr,context);
}
extern "C" int temp_completion_execute32_with_request(uint64_t ticket,
    int (*finish)(void *,const TempCompletionRequest32 *),void *context) {
    return execute32(ticket,nullptr,finish,context);
}
extern "C" int temp_completion_cancel32(uint64_t ticket) {
    std::lock_guard<std::mutex> lock(guard);Slot *s=find(ticket);
    if(!s || s->state!=1)return 0;retire(*s);return 1;
}
extern "C" int temp_completion_callback_pending(uint64_t ticket) {
    std::lock_guard<std::mutex> lock(guard);Slot *s=find(ticket);
    return s && s->state==1 && !s->request.destination && s->request.before_signal;
}
extern "C" uint32_t temp_completion_pending_jobs(void){std::lock_guard<std::mutex> lock(guard);return pending;}
extern "C" uint32_t temp_completion_job_storage_bytes(void){return sizeof(slots)+sizeof(guard)+sizeof(pending);}
