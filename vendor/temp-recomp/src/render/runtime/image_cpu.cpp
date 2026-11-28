#include "image_cpu.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <atomic>
#ifdef _MSC_VER
#include <intrin.h>
#define TEMP_IMAGE_CALLER() ((uintptr_t)_ReturnAddress())
#else
#define TEMP_IMAGE_CALLER() ((uintptr_t)__builtin_return_address(0))
#endif
static_assert(sizeof(TempImageCpuAccess)==40,"CPU access table ABI");
extern "C" {
TempImageCpuAccess temp_image_cpu_access_rows[TEMP_IMAGE_CPU_ACCESS_ROWS];
TempImageCpuAccessStats temp_image_cpu_access_counters;
volatile LONG temp_image_cpu_access_revision;
}

extern "C" {TempImageCpuStats temp_image_cpu_counters;TempImageCpuProfile temp_image_cpu_profile_counters;}
#define stats temp_image_cpu_counters
namespace {
struct Range {unsigned bank;size_t offset,bytes;};
struct Protection {void *base;size_t bytes;DWORD original;};
SRWLOCK lock=SRWLOCK_INIT;
CONDITION_VARIABLE changed=CONDITION_VARIABLE_INIT;
TempImageCpuBank banks[TEMP_IMAGE_CPU_BANKS];
Range ranges[TEMP_IMAGE_CPU_SPANS];Protection protected_views[TEMP_IMAGE_CPU_SPANS*TEMP_IMAGE_CPU_ALIASES];
unsigned bank_count,range_count,view_count;
DWORD page_size;
volatile LONG online,owner;
std::atomic<bool> requested{false};
bool publishing,failed,profile_enabled;
double profile_frequency;
double profile_time() {
    if(!profile_enabled)return 0;
    LARGE_INTEGER now;QueryPerformanceCounter(&now);
    return (double)now.QuadPart/profile_frequency;
}
int (*publisher)(void *);void *publisher_context;PVOID handler;

bool contains(const void *base,size_t bytes,const void *p,size_t n) {
    uintptr_t b=(uintptr_t)base,a=(uintptr_t)p;
    return base && n && a>=b && a-b<bytes && n<=bytes-(a-b);
}
bool overlaps(const void *base,size_t bytes,const void *p,size_t n) {
    uintptr_t b=(uintptr_t)base,a=(uintptr_t)p;
    return base && p && bytes && n && (a>=b?a-b<bytes:b-a<n);
}
bool touched(const void *p,size_t n) {
    for(unsigned i=0;i<view_count;++i)
        if(overlaps(protected_views[i].base,protected_views[i].bytes,p,n))return true;
    return false;
}
bool restore() {
    double began=profile_time();
    for(unsigned i=0;i<view_count;++i) {
        DWORD ignored;
        if(profile_enabled)++temp_image_cpu_profile_counters.restores;
        if(!VirtualProtect(protected_views[i].base,protected_views[i].bytes,
                           protected_views[i].original,&ignored)) {
            fprintf(stderr,"[IMAGE-CPU] cannot restore protected alias; refusing stale CPU access\n");
            abort();
        }
    }
    if(profile_enabled)temp_image_cpu_profile_counters.restore_seconds+=profile_time()-began;
    view_count=range_count=0;requested=false;
    WakeAllConditionVariable(&changed);return true;
}
bool run_publication() {
    /* Called with the lock held; release it around graphics/alias callbacks. */
    if(!range_count)return true;
    if(publishing || failed || GetCurrentThreadId()!=(DWORD)InterlockedCompareExchange(&owner,0,0))return false;
    publishing=true;auto callback=publisher;void *context=publisher_context;
    ReleaseSRWLockExclusive(&lock);
    int success=callback && callback(context);
    AcquireSRWLockExclusive(&lock);
    if(success){if(range_count){restore();++stats.publications;}}
    else {failed=true;++stats.failures;WakeAllConditionVariable(&changed);}
    publishing=false;WakeAllConditionVariable(&changed);return success!=0;
}
/* Called only under the existing exclusive metadata lock. Diagnostics never
 * perform allocation, stack walking, symbols or protected image reads. */
void trace_access(const void *p,size_t n,uint32_t kind,uintptr_t caller) {
    if(!profile_enabled)return;
    uint32_t bank=UINT32_MAX;uint64_t offset=0;
    if(kind!=TEMP_IMAGE_CPU_ALL)for(unsigned b=0;b<bank_count && bank==UINT32_MAX;++b)
        for(unsigned a=0;a<banks[b].count;++a) {
            auto view=banks[b].aliases[a];
            if(overlaps(view.base,view.bytes,p,n)) {
                bank=b;offset=(uintptr_t)p>=(uintptr_t)view.base?(uintptr_t)p-(uintptr_t)view.base:0;break;
            }
        }
    InterlockedIncrement(&temp_image_cpu_access_revision);
    unsigned slot=TEMP_IMAGE_CPU_ACCESS_ROWS;
    for(unsigned i=0;i<TEMP_IMAGE_CPU_ACCESS_ROWS;++i) {
        auto &row=temp_image_cpu_access_rows[i];
        if(!row.count || (row.caller==caller && row.kind==kind && row.bank==bank)){slot=i;break;}
    }
    if(slot==TEMP_IMAGE_CPU_ACCESS_ROWS)++temp_image_cpu_access_counters.overflow;
    else {
        auto &row=temp_image_cpu_access_rows[slot];row.caller=caller;row.kind=kind;row.bank=bank;
        ++row.count;row.requested_bytes+=n;row.last_offset=offset;
        ++temp_image_cpu_access_counters.recorded;
    }
    InterlockedIncrement(&temp_image_cpu_access_revision);
}
bool barrier(const void *p,size_t n,bool all,bool fault,uint32_t kind,uintptr_t caller) {
    if(!InterlockedCompareExchange(&online,0,0))return !fault;
    AcquireSRWLockExclusive(&lock);
    if(!(all?range_count!=0:touched(p,n))) {
        ReleaseSRWLockExclusive(&lock);return true;
    }
    trace_access(p,n,kind,caller);
    if(fault)++stats.faults;
    bool success;
    if(GetCurrentThreadId()==(DWORD)InterlockedCompareExchange(&owner,0,0))success=run_publication();
    else {
        requested=true;++stats.requests;
        /* Shutdown cancels waiters; timeout fails closed, never exposes stale pixels. */
        ULONGLONG deadline=GetTickCount64()+30000;
        while(range_count && !failed && InterlockedCompareExchange(&online,0,0)) {
            ULONGLONG now=GetTickCount64();
            if(now>=deadline || !SleepConditionVariableSRW(&changed,&lock,(DWORD)(deadline-now),0))break;
        }
        success=!range_count && !failed;
    }
    ReleaseSRWLockExclusive(&lock);return success;
}
LONG CALLBACK access_fault(EXCEPTION_POINTERS *exception) {
    EXCEPTION_RECORD *e=exception->ExceptionRecord;
    if(e->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION || e->NumberParameters<2 ||
       e->ExceptionInformation[0]>1 || !InterlockedCompareExchange(&online,0,0))return EXCEPTION_CONTINUE_SEARCH;
    const void *p=(const void *)e->ExceptionInformation[1];
    AcquireSRWLockShared(&lock);bool owned=touched(p,1);ReleaseSRWLockShared(&lock);
    if(!owned) {
        /* A hardware fault may arrive after several image epochs completed.
         * A registered public view that is now writable can retry. External
         * read-only/no-access changes and addresses outside our views must
         * still reach the application's original exception handler. */
        AcquireSRWLockShared(&lock);bool registered=false;
        for(unsigned b=0;b<bank_count;++b)for(unsigned a=0;a<banks[b].count;++a)
            if(contains(banks[b].aliases[a].base,banks[b].aliases[a].bytes,p,1)){registered=true;break;}
        MEMORY_BASIC_INFORMATION m;
        bool retry=registered && VirtualQuery(p,&m,sizeof(m)) && m.State==MEM_COMMIT &&
                   (m.Protect==PAGE_READWRITE || m.Protect==PAGE_EXECUTE_READWRITE);
        ReleaseSRWLockShared(&lock);
        return retry?EXCEPTION_CONTINUE_EXECUTION:EXCEPTION_CONTINUE_SEARCH;
    }
    return barrier(p,1,false,true,e->ExceptionInformation[0]?TEMP_IMAGE_CPU_WRITE:TEMP_IMAGE_CPU_READ,
                   (uintptr_t)e->ExceptionAddress)?EXCEPTION_CONTINUE_EXECUTION:EXCEPTION_CONTINUE_SEARCH;
}
bool uniform_writable(void *base,size_t bytes,DWORD *protect) {
    uintptr_t p=(uintptr_t)base,end=p+bytes;DWORD first=0;
    if(end<p)return false;
    while(p<end) {
        MEMORY_BASIC_INFORMATION m;
        if(profile_enabled)++temp_image_cpu_profile_counters.queries;
        if(!VirtualQuery((void *)p,&m,sizeof(m)) || m.State!=MEM_COMMIT || m.Type!=MEM_MAPPED ||
           (m.Protect!=PAGE_READWRITE && m.Protect!=PAGE_EXECUTE_READWRITE))return false;
        if(first && m.Protect!=first)return false;
        first=m.Protect;uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;
        if(next<=p)return false;p=next<end?next:end;
    }
    *protect=first;return first!=0;
}
/* Uniform original protection, including pages already held by this owner.
 * External NOACCESS pages must never be mistaken for our protected aliases. */
bool uniform_owned_writable(void *base,size_t bytes,DWORD *protect) {
    uintptr_t p=(uintptr_t)base,end=p+bytes;DWORD first=0;
    if(end<p)return false;
    while(p<end) {
        MEMORY_BASIC_INFORMATION m;
        if(profile_enabled)++temp_image_cpu_profile_counters.queries;
        if(!VirtualQuery((void *)p,&m,sizeof(m)) || m.State!=MEM_COMMIT || m.Type!=MEM_MAPPED)return false;
        uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;DWORD original=m.Protect;
        bool held=false;
        for(unsigned i=0;i<view_count;++i)if(contains(protected_views[i].base,protected_views[i].bytes,(void *)p,1)) {
            held=true;if(m.Protect!=PAGE_NOACCESS)return false;
            original=protected_views[i].original;
            uintptr_t last=(uintptr_t)protected_views[i].base+protected_views[i].bytes;
            if(next>last)next=last;break;
        }
        if(!held && original!=PAGE_READWRITE && original!=PAGE_EXECUTE_READWRITE)return false;
        if(first && first!=original)return false;first=original;
        if(next<=p)return false;p=next<end?next:end;
    }
    *protect=first;return first!=0;
}

}
extern "C" {
int temp_image_cpu_access_snapshot(unsigned slot,TempImageCpuAccess *out) {
    if(!out || slot>=TEMP_IMAGE_CPU_ACCESS_ROWS)return 0;
    AcquireSRWLockShared(&lock);bool valid=temp_image_cpu_access_rows[slot].count!=0;
    if(valid)*out=temp_image_cpu_access_rows[slot];
    ReleaseSRWLockShared(&lock);return valid;
}
void temp_image_cpu_access_stats(TempImageCpuAccessStats *out) {
    if(!out)return;AcquireSRWLockShared(&lock);*out=temp_image_cpu_access_counters;ReleaseSRWLockShared(&lock);
}
int temp_image_cpu_profile_enable(int enabled) {
    AcquireSRWLockExclusive(&lock);
    if(online || range_count){ReleaseSRWLockExclusive(&lock);return 0;}
    LARGE_INTEGER frequency;bool valid=!enabled ||
        (QueryPerformanceFrequency(&frequency) && frequency.QuadPart>0);
    if(valid){profile_enabled=enabled!=0;profile_frequency=enabled?(double)frequency.QuadPart:0;}
    ReleaseSRWLockExclusive(&lock);return valid;
}
void temp_image_cpu_profile_stats(TempImageCpuProfile *out) {
    if(!out)return;AcquireSRWLockShared(&lock);*out=temp_image_cpu_profile_counters;ReleaseSRWLockShared(&lock);
}
void temp_image_cpu_bind_thread(void){InterlockedExchange(&owner,(LONG)GetCurrentThreadId());}
int temp_image_cpu_start(const TempImageCpuBank *input,unsigned count,int (*publish)(void *),void *context) {
    if(!input || !count || count>TEMP_IMAGE_CPU_BANKS || !publish)return 0;
    AcquireSRWLockExclusive(&lock);
    if(online || range_count){ReleaseSRWLockExclusive(&lock);return 0;}
    SYSTEM_INFO system;GetSystemInfo(&system);page_size=system.dwPageSize;
    bool valid=page_size && !(page_size&(page_size-1));
    for(unsigned b=0;valid && b<count;++b) {
        const auto &bank=input[b];
        valid=bank.publication && bank.bytes && bank.bytes%page_size==0 &&
              (uintptr_t)bank.publication%page_size==0 && bank.count && bank.count<=TEMP_IMAGE_CPU_ALIASES;
        /* Private backing belongs exclusively to this owner until stop. Validate
         * the complete view once; only public aliases can change protection. */
        DWORD private_protect;
        if(valid)valid=uniform_writable(bank.publication,bank.bytes,&private_protect);
        for(unsigned a=0;valid && a<bank.count;++a) {
            auto view=bank.aliases[a];
            valid=view.base && view.bytes && view.bytes<=bank.bytes && view.bytes%page_size==0 &&
                  (uintptr_t)view.base%page_size==0 && !overlaps(view.base,view.bytes,bank.publication,bank.bytes);
            for(unsigned i=0;valid && i<b;++i)
                valid=!overlaps(view.base,view.bytes,input[i].publication,input[i].bytes);
            for(unsigned bb=0;valid && bb<=b;++bb)
                for(unsigned aa=0;valid && aa<input[bb].count;++aa)
                    if(bb!=b || aa!=a)valid=!overlaps(view.base,view.bytes,input[bb].aliases[aa].base,input[bb].aliases[aa].bytes);
        }
    }
    if(valid) {
        std::memcpy(banks,input,count*sizeof(*input));bank_count=count;
        publisher=publish;publisher_context=context;failed=requested=publishing=false;stats={};temp_image_cpu_profile_counters={};
        InterlockedIncrement(&temp_image_cpu_access_revision);
        std::memset(temp_image_cpu_access_rows,0,sizeof(temp_image_cpu_access_rows));
        temp_image_cpu_access_counters={};
        InterlockedIncrement(&temp_image_cpu_access_revision);
        handler=AddVectoredExceptionHandler(1,access_fault);
        valid=handler!=nullptr;if(valid)InterlockedExchange(&online,1);
    }
    ReleaseSRWLockExclusive(&lock);return valid;
}
static int park_images(const TempImageCpuSpan *spans,unsigned count,bool extend) {
    if(!online || !spans || !count || count>(extend?TEMP_IMAGE_CPU_SPANS:2) ||
       GetCurrentThreadId()!=(DWORD)InterlockedCompareExchange(&owner,0,0))return 0;
    AcquireSRWLockExclusive(&lock);
    Range proposed[TEMP_IMAGE_CPU_SPANS]={};unsigned proposed_count=0;bool valid=!failed && !publishing;
    for(unsigned s=0;valid && s<count;++s) {
        bool found=false;
        for(unsigned b=0;!found && b<bank_count;++b)for(unsigned a=0;a<banks[b].count;++a) {
            auto view=banks[b].aliases[a];
            if(!contains(view.base,view.bytes,spans[s].base,spans[s].bytes))continue;
            size_t offset=(uintptr_t)spans[s].base-(uintptr_t)view.base;
            size_t first=offset&~(size_t)(page_size-1),last=offset+spans[s].bytes;
            if(last>SIZE_MAX-(page_size-1)){valid=false;break;}
            last=(last+page_size-1)&~(size_t)(page_size-1);
            proposed[proposed_count++]={b,first,last-first};found=true;break;
        }
        valid=valid && found;
    }
    /* Preserve original ordering for the original API; normalize growing
     * multi-image unions so argument/alias order cannot change their identity. */
    if(extend)for(unsigned i=1;i<proposed_count;++i) {
        Range item=proposed[i];unsigned j=i;
        while(j && (proposed[j-1].bank>item.bank ||
            (proposed[j-1].bank==item.bank && proposed[j-1].offset>item.offset))) {
            proposed[j]=proposed[j-1];--j;
        }
        proposed[j]=item;
    }
    for(unsigned i=0;i<proposed_count;++i)for(unsigned j=i+1;j<proposed_count;) {
        auto &a=proposed[i];auto &b=proposed[j];
        size_t end_a=a.offset+a.bytes,end_b=b.offset+b.bytes;
        if(a.bank==b.bank && a.offset<=end_b && b.offset<=end_a) {
            size_t first=a.offset<b.offset?a.offset:b.offset,last=end_a>end_b?end_a:end_b;
            a.offset=first;a.bytes=last-first;
            for(unsigned k=j+1;k<proposed_count;++k)proposed[k-1]=proposed[k];--proposed_count;
        } else ++j;
    }
    if(valid && range_count) {
        bool same=range_count==proposed_count;
        for(unsigned i=0;same && i<range_count;++i)
            same=ranges[i].bank==proposed[i].bank && ranges[i].offset==proposed[i].offset && ranges[i].bytes==proposed[i].bytes;
        if(same){++stats.reuses;ReleaseSRWLockExclusive(&lock);return 1;}
        if(!extend){++stats.rejected;ReleaseSRWLockExclusive(&lock);return 0;}
        /* Growth may never forget an unpublished image or expose its aliases. */
        for(unsigned i=0;valid && i<range_count;++i) {
            bool covered=false;
            for(unsigned j=0;j<proposed_count;++j)if(ranges[i].bank==proposed[j].bank &&
                ranges[i].offset>=proposed[j].offset && ranges[i].offset-proposed[j].offset<proposed[j].bytes &&
                ranges[i].bytes<=proposed[j].bytes-(ranges[i].offset-proposed[j].offset)){covered=true;break;}
            valid=covered;
        }
    }
    double validation_began=profile_time();
    Protection candidates[TEMP_IMAGE_CPU_SPANS*TEMP_IMAGE_CPU_ALIASES]={};unsigned candidate_count=0;
    for(unsigned i=0;valid && i<proposed_count;++i) {
        auto range=proposed[i];auto &bank=banks[range.bank];
        for(unsigned a=0;valid && a<bank.count;++a) {
            auto view=bank.aliases[a];if(range.offset>=view.bytes)continue;
            size_t bytes=range.bytes<view.bytes-range.offset?range.bytes:view.bytes-range.offset;
            auto &candidate=candidates[candidate_count++];candidate.base=(char *)view.base+range.offset;candidate.bytes=bytes;
            valid=uniform_owned_writable(candidate.base,candidate.bytes,&candidate.original);
        }
    }
    if(profile_enabled)temp_image_cpu_profile_counters.validation_seconds+=profile_time()-validation_began;
    /* Protect only new gaps. Rollback must never temporarily make an old
     * unpublished page accessible, even while the metadata lock is held. */
    Protection added[(TEMP_IMAGE_CPU_SPANS*2+1)*TEMP_IMAGE_CPU_ALIASES]={};unsigned added_count=0;
    if(valid) {
        double protect_began=profile_time();
        for(unsigned i=0;valid && i<candidate_count;++i) {
            uintptr_t cursor=(uintptr_t)candidates[i].base,end=cursor+candidates[i].bytes;
            while(valid && cursor<end) {
                uintptr_t stop=end;bool held=false;
                for(unsigned j=0;j<view_count;++j) {
                    uintptr_t first=(uintptr_t)protected_views[j].base,last=first+protected_views[j].bytes;
                    if(cursor>=first && cursor<last){cursor=last<end?last:end;held=true;break;}
                    if(first>cursor && first<stop)stop=first;
                }
                if(held)continue;
                DWORD old;
                if(profile_enabled)++temp_image_cpu_profile_counters.protects;
                if(added_count==sizeof(added)/sizeof(*added) ||
                   !VirtualProtect((void *)cursor,stop-cursor,PAGE_NOACCESS,&old)){valid=false;break;}
                added[added_count++]={(void *)cursor,stop-cursor,candidates[i].original};cursor=stop;
            }
        }
        if(profile_enabled)temp_image_cpu_profile_counters.protect_seconds+=profile_time()-protect_began;
        if(valid) {
            bool growing=range_count!=0;
            std::memcpy(protected_views,candidates,candidate_count*sizeof(*candidates));view_count=candidate_count;
            std::memcpy(ranges,proposed,proposed_count*sizeof(*ranges));range_count=proposed_count;
            if(growing)++stats.reuses;else ++stats.parks;
        } else for(unsigned i=0;i<added_count;++i) {
            DWORD ignored;
            if(!VirtualProtect(added[i].base,added[i].bytes,added[i].original,&ignored)) {
                fprintf(stderr,"[IMAGE-CPU] cannot roll back new alias protection; refusing stale access\n");abort();
            }
            if(profile_enabled)++temp_image_cpu_profile_counters.restores;
        }
    }
    if(!valid)++stats.rejected;
    ReleaseSRWLockExclusive(&lock);return valid;
}
int temp_image_cpu_park(const TempImageCpuSpan *spans,unsigned count){return park_images(spans,count,false);}
int temp_image_cpu_extend(const TempImageCpuSpan *spans,unsigned count){return park_images(spans,count,true);}

int temp_image_cpu_pump(void) {
    if(!online || !requested.load(std::memory_order_acquire))return 1;
    AcquireSRWLockExclusive(&lock);
    bool success=!requested || run_publication();ReleaseSRWLockExclusive(&lock);return success;
}
void temp_image_cpu_complete(void) {
    if(!online)return;
    AcquireSRWLockExclusive(&lock);
    if(range_count && GetCurrentThreadId()==(DWORD)InterlockedCompareExchange(&owner,0,0)){restore();++stats.publications;}
    ReleaseSRWLockExclusive(&lock);
}
int temp_image_cpu_barrier_at(const void *p,size_t n,uintptr_t caller) {
    if(!online)return 1;
    if(!n) {
        /* Whole reservation operations are bounded to this public view.
         * SIZE_MAX would falsely overlap unrelated higher virtual aliases. */
        n=1;AcquireSRWLockShared(&lock);
        for(unsigned b=0;b<bank_count;++b)for(unsigned a=0;a<banks[b].count;++a) {
            auto view=banks[b].aliases[a];
            if(contains(view.base,view.bytes,p,1))n=view.bytes-((uintptr_t)p-(uintptr_t)view.base);
        }
        ReleaseSRWLockShared(&lock);
    }
    return barrier(p,n,false,false,TEMP_IMAGE_CPU_BARRIER,caller);
}
int temp_image_cpu_barrier(const void *p,size_t n){return temp_image_cpu_barrier_at(p,n,TEMP_IMAGE_CALLER());}
int temp_image_cpu_barrier_all(void){return barrier(nullptr,0,true,false,TEMP_IMAGE_CPU_ALL,TEMP_IMAGE_CALLER());}
void *temp_image_cpu_publication(const void *p,size_t n) {
    if(!online)return (void *)p;
    AcquireSRWLockShared(&lock);void *result=(void *)p;
    if(GetCurrentThreadId()==(DWORD)InterlockedCompareExchange(&owner,0,0))
        for(unsigned i=0;i<view_count;++i)if(contains(protected_views[i].base,protected_views[i].bytes,p,n)) {
            for(unsigned b=0;b<bank_count;++b)for(unsigned a=0;a<banks[b].count;++a)
                if(contains(banks[b].aliases[a].base,banks[b].aliases[a].bytes,p,n))
                    result=(char *)banks[b].publication+((uintptr_t)p-(uintptr_t)banks[b].aliases[a].base);
            break;
        }
    ReleaseSRWLockShared(&lock);return result;
}
int temp_image_cpu_managed(const void *p,size_t n) {
    if(!online)return 0;AcquireSRWLockShared(&lock);bool result=false;
    for(unsigned i=0;i<view_count;++i)if(contains(protected_views[i].base,protected_views[i].bytes,p,n)){result=true;break;}
    ReleaseSRWLockShared(&lock);return result;
}
int temp_image_cpu_stop(void) {
    if(!temp_image_cpu_barrier_all())return 0;
    AcquireSRWLockExclusive(&lock);
    while(publishing) {
        if(GetCurrentThreadId()==(DWORD)InterlockedCompareExchange(&owner,0,0) ||
           !SleepConditionVariableSRW(&changed,&lock,30000,0)){ReleaseSRWLockExclusive(&lock);return 0;}
    }
    InterlockedExchange(&online,0);WakeAllConditionVariable(&changed);
    PVOID old=handler;handler=nullptr;bank_count=0;publisher=nullptr;publisher_context=nullptr;
    ReleaseSRWLockExclusive(&lock);if(old)RemoveVectoredExceptionHandler(old);return 1;
}
void temp_image_cpu_stats(TempImageCpuStats *out){if(!out)return;AcquireSRWLockShared(&lock);*out=stats;ReleaseSRWLockShared(&lock);}
}
