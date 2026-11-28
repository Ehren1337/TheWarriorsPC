#include "temp_symbols.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <cstdlib>
#include <cstring>
static INIT_ONCE once=INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION lock;
static thread_local unsigned depth;
static HANDLE session;
static bool attempted,ready;
static BOOL CALLBACK initialize(PINIT_ONCE,PVOID,PVOID *) {
    InitializeCriticalSection(&lock);return TRUE;
}
extern "C" void temp_dbghelp_Init(void) {InitOnceExecuteOnce(&once,initialize,nullptr,nullptr);}
extern "C" void temp_dbghelp_Lock(void) {temp_dbghelp_Init();EnterCriticalSection(&lock);++depth;}
extern "C" void temp_dbghelp_Unlock(void) {--depth;LeaveCriticalSection(&lock);}
static void shutdown_symbols() {
    temp_dbghelp_Lock();
    if(ready){SymCleanup(session);ready=false;}
    if(session){CloseHandle(session);session=nullptr;}
    temp_dbghelp_Unlock();
}
extern "C" int temp_symbols_init(void) {
    temp_dbghelp_Lock();
    if(!attempted) {
        attempted=true;
        // A distinct real process handle keeps this session separate from Tracy.
        if(DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&session,0,FALSE,DUPLICATE_SAME_ACCESS)) {
            SymSetOptions(SymGetOptions()|SYMOPT_DEFERRED_LOADS|SYMOPT_UNDNAME|SYMOPT_LOAD_LINES);
            ready=SymInitialize(session,nullptr,TRUE)!=FALSE;
            if(ready)std::atexit(shutdown_symbols);
            else {CloseHandle(session);session=nullptr;}
        }
    }
    int result=ready?1:0;temp_dbghelp_Unlock();return result;
}
extern "C" int temp_symbols_name(uint64_t address,char *name,uint32_t capacity,uint64_t *displacement) {
    if(!name || !capacity || !displacement || depth)return 0;
    temp_dbghelp_Init();
    if(!TryEnterCriticalSection(&lock))return 0;
    ++depth;
    alignas(SYMBOL_INFO) unsigned char storage[sizeof(SYMBOL_INFO)+512]{};
    auto *symbol=reinterpret_cast<SYMBOL_INFO *>(storage);symbol->SizeOfStruct=sizeof(SYMBOL_INFO);symbol->MaxNameLen=511;
    DWORD64 offset=0;
    bool found=ready && SymFromAddr(session,address,&offset,symbol) && symbol->NameLen<capacity;
    if(found){std::memcpy(name,symbol->Name,symbol->NameLen);name[symbol->NameLen]=0;*displacement=offset;}
    --depth;LeaveCriticalSection(&lock);return found?1:0;
}
#else
extern "C" void temp_dbghelp_Init(void) {}
extern "C" void temp_dbghelp_Lock(void) {}
extern "C" void temp_dbghelp_Unlock(void) {}
extern "C" int temp_symbols_init(void) {return 0;}
extern "C" int temp_symbols_name(uint64_t,char *,uint32_t,uint64_t *) {return 0;}
#endif
