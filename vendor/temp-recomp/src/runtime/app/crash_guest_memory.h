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
// Moved from the project's bundled runtime/app/crash_guest_memory.h.
#pragma once
#include <windows.h>
#include <dbghelp.h>
#include <array>
#include <cstdint>
#include <span>
#include <limits>

namespace app {
// Extra diagnostic selections only;the ordinary dump may contain other memory.
class GuestCrashMemory final {
public:
    static constexpr uint32_t PageBytes=4096,MaxPages=32,MaxRoots=16;
    static constexpr ULONG StreamType=0x54524347;
    struct Metadata {
        uint32_t magic=0x47524354,version=1,page_bytes=PageBytes,max_pages=MaxPages;
        uint64_t guest_base=0,guest_bytes=0;
        uint32_t root_count=0,selected_count=0;
        std::array<uint32_t,MaxRoots> roots{};
        std::array<uint32_t,MaxPages> pages{};
    };
private:
    Metadata metadata_{};
    uint32_t next_=0,emitted_=0,skipped_=0;
    static bool Readable(uintptr_t at,size_t bytes)noexcept{
        MEMORY_BASIC_INFORMATION info{};
        if(!bytes||VirtualQuery(reinterpret_cast<const void*>(at),&info,sizeof(info))!=sizeof(info)||info.State!=MEM_COMMIT||
           (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const DWORD access=info.Protect&0xff;
        if(access!=PAGE_READONLY&&access!=PAGE_READWRITE&&access!=PAGE_WRITECOPY&&access!=PAGE_EXECUTE_READ&&
           access!=PAGE_EXECUTE_READWRITE&&access!=PAGE_EXECUTE_WRITECOPY)return false;
        const auto begin=reinterpret_cast<uintptr_t>(info.BaseAddress);
        return at>=begin&&at-begin<=info.RegionSize&&bytes<=info.RegionSize-(at-begin);
    }
    bool Address(uint64_t guest,size_t bytes,uintptr_t&host)const noexcept{
        if(guest<PageBytes||guest>=metadata_.guest_bytes||bytes>metadata_.guest_bytes-guest||
           metadata_.guest_base>std::numeric_limits<uintptr_t>::max()-guest)return false;
        host=uintptr_t(metadata_.guest_base+guest);return Readable(host,bytes);
    }
    void Add(uint64_t guest)noexcept{
        if(metadata_.selected_count==MaxPages||guest>UINT32_MAX)return;
        const auto page=uint32_t(guest)&~(PageBytes-1);
        for(uint32_t i=0;i<metadata_.selected_count;++i)if(metadata_.pages[i]==page)return;
        uintptr_t host;if(Address(page,PageBytes,host))metadata_.pages[metadata_.selected_count++]=page;
    }
public:
    // Called only while writing an opt-in crash dump.No guest locks or writes.
    void Collect(uint8_t*base,uint64_t bytes,std::span<const uint32_t>roots)noexcept{
        metadata_=Metadata{};next_=emitted_=skipped_=0;
        const auto native=reinterpret_cast<uintptr_t>(base);
        if(!native||(native&(PageBytes-1))||!bytes||bytes>(uint64_t(1)<<32)||native>std::numeric_limits<uintptr_t>::max()-bytes)return;
        metadata_.guest_base=native;metadata_.guest_bytes=bytes;
        metadata_.root_count=uint32_t(roots.size()<MaxRoots?roots.size():MaxRoots);
        for(uint32_t i=0;i<metadata_.root_count;++i){metadata_.roots[i]=roots[i];Add(roots[i]);Add(uint64_t(roots[i])+127);}
        // One bounded level of pointer-like words;round-robin across roots so
        // a large table cannot consume the whole budget before the other roots.
        for(unsigned word=0;word<32&&metadata_.selected_count<MaxPages;++word)
            for(uint32_t i=0;i<metadata_.root_count&&metadata_.selected_count<MaxPages;++i){
                uintptr_t host;const uint64_t guest=uint64_t(metadata_.roots[i])+word*4;
                if(!Address(guest,4,host))continue;
                uint32_t value=0;SIZE_T read=0;
                if(ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(host),&value,4,&read)&&read==4)Add(value);
            }
    }
    const Metadata&Info()const noexcept{return metadata_;}
    uint32_t Emitted()const noexcept{return emitted_;}
    uint32_t Skipped()const noexcept{return skipped_;}
    static BOOL CALLBACK Callback(PVOID opaque,PMINIDUMP_CALLBACK_INPUT input,PMINIDUMP_CALLBACK_OUTPUT output)noexcept{
        if(!opaque||!input||!output)return FALSE;
        auto&self=*static_cast<GuestCrashMemory*>(opaque);
        switch(input->CallbackType){
        case MemoryCallback:
            while(self.next_<self.metadata_.selected_count){
                uintptr_t host;const auto guest=self.metadata_.pages[self.next_++];
                if(!self.Address(guest,PageBytes,host)){++self.skipped_;continue;}
                output->MemoryBase=host;output->MemorySize=PageBytes;++self.emitted_;return TRUE;
            }
            output->MemorySize=0;return FALSE;
        case IncludeModuleCallback:case IncludeThreadCallback:case ModuleCallback:case ThreadCallback:case ThreadExCallback:return TRUE;
        case SecondaryFlagsCallback:output->SecondaryFlags=0;return TRUE;
        case CancelCallback:output->CheckCancel=FALSE;output->Cancel=FALSE;return TRUE;
        case IoStartCallback:return FALSE; // Keep DbgHelp file I/O;no custom stream writer.
        case IsProcessSnapshotCallback:output->Status=S_OK;return TRUE; // Real process handle,not PSS snapshot.
        case VmStartCallback:output->Status=S_OK;return TRUE;
        default:return FALSE;
        }
    }
};
static_assert(sizeof(GuestCrashMemory::Metadata)<=4096);
inline bool GuestCrashMemoryRequested()noexcept{
    wchar_t value[8]{};const DWORD n=GetEnvironmentVariableW(L"TEMP_RECOMP_CRASH_GUEST_MEMORY",value,8);
    return n==1&&value[0]==L'1';
}
}
