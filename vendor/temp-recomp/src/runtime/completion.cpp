#include "completion.h"
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
static volatile LONG waiters;
static uint32_t load(volatile uint32_t *p) {return (uint32_t)InterlockedCompareExchange((volatile LONG*)p,0,0);}
static uint64_t load(volatile uint64_t *p) {return (uint64_t)InterlockedCompareExchange64((volatile LONG64*)p,0,0);}
template<class T> static int valid(volatile T *p) {return p && !((uintptr_t)p&(sizeof(T)-1));}
template<class T> static int wait(volatile T *p,T issued,T target,T *result) {
    if(!valid(p) || !result || ((uintptr_t)result&(sizeof(T)-1)) || (uintptr_t)result==(uintptr_t)p)return 0;
    T observed=load(p);
    if((T)(issued-target)>=(T)(issued-observed)){*result=observed;return 1;}
    InterlockedIncrement(&waiters);
    /* Count before rechecking: a concurrent publish either wakes us or is
     * observed before sleeping. WaitOnAddress itself rejects a changed value. */
    int success=1;
    for(;;) {
        observed=load(p);
        if((T)(issued-target)>=(T)(issued-observed))break;
        if(!WaitOnAddress((volatile VOID*)p,&observed,sizeof(T),10) && GetLastError()!=ERROR_TIMEOUT) {success=0;break;}
    }
    InterlockedDecrement(&waiters);
    if(success)*result=observed;
    return success;
}
extern "C" int temp_completion_wait32(volatile uint32_t *p,uint32_t issued,uint32_t target,uint32_t *result) {return wait(p,issued,target,result);}
extern "C" int temp_completion_wait64(volatile uint64_t *p,uint64_t issued,uint64_t target,uint64_t *result) {return wait(p,issued,target,result);}
extern "C" int temp_completion_signal32(volatile uint32_t *p,uint32_t value) {
    if(!valid(p))return 0;
    InterlockedExchange((volatile LONG*)p,(LONG)value);
    if(InterlockedCompareExchange(&waiters,0,0))WakeByAddressAll((PVOID)p);
    return 1;
}
extern "C" int temp_completion_signal64(volatile uint64_t *p,uint64_t value) {
    if(!valid(p))return 0;
    InterlockedExchange64((volatile LONG64*)p,(LONG64)value);
    if(InterlockedCompareExchange(&waiters,0,0))WakeByAddressAll((PVOID)p);
    return 1;
}
extern "C" uint32_t temp_completion_waiter_count(void) {return (uint32_t)InterlockedCompareExchange(&waiters,0,0);}
#else
extern "C" int temp_completion_wait32(volatile uint32_t*,uint32_t,uint32_t,uint32_t*) {return 0;}
extern "C" int temp_completion_wait64(volatile uint64_t*,uint64_t,uint64_t,uint64_t*) {return 0;}
extern "C" int temp_completion_signal32(volatile uint32_t*,uint32_t) {return 0;}
extern "C" int temp_completion_signal64(volatile uint64_t*,uint64_t) {return 0;}
extern "C" uint32_t temp_completion_waiter_count(void) {return 0;}
#endif
