#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
namespace xdk {
inline bool SourceCommandTraceEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return v&&std::strcmp(v,"1")==0;}();
    return enabled;
}
struct SourceCommandDiagnostics {
    struct Event{const char*kind=nullptr;uint32_t cursor=0,end=0,word=0,time=0;size_t thread=0;};
    std::array<Event,64>events{};unsigned next=0,count=0;std::mutex lock;
    void Record(const char*kind,uint32_t cursor,uint32_t end,uint32_t word,uint32_t time){
        std::lock_guard guard(lock);events[next]={kind,cursor,end,word,time,std::hash<std::thread::id>{}(std::this_thread::get_id())};
        next=(next+1)%events.size();count=std::min<unsigned>(count+1,events.size());
    }
    void Dump(){
        std::lock_guard guard(lock);
        for(unsigned i=0;i<count;++i){const auto&e=events[(next+events.size()-count+i)%events.size()];
            std::fprintf(stderr,"source cursor trace:%s thread %zx cursor %08X end %08X word %08X time %08X\n",e.kind,e.thread,e.cursor,e.end,e.word,e.time);}
    }
};
inline SourceCommandDiagnostics&SourceCommands(){static SourceCommandDiagnostics value;return value;}
inline void TraceSourceCommand(const char*kind,uint32_t cursor,uint32_t end,uint32_t word,uint32_t time){
    if(SourceCommandTraceEnabled())SourceCommands().Record(kind,cursor,end,word,time);
}
inline void DumpSourceCommands(){if(SourceCommandTraceEnabled())SourceCommands().Dump();}
}
