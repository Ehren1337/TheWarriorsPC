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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/xgraphics.cpp.
// Automatically matched XGRPH library boundary. Native linking is opt-in;
// native mode rejects unsupported inputs;the reference switch selects the original.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>
#include "xdk/hle.h"
#include "core/log.h"
#include "vertex_fragments.h"
#include "vertex_link_policy.h"
#include "source_address_span.h"
#include "../guest_memory.h"
#include <optional>
#include <string>

#ifndef HAS_XGRPH_LinkVertexFragments
#define HAS_XGRPH_LinkVertexFragments 0
#endif

#if HAS_XGRPH_LinkVertexFragments
X86_FUNC(GUEST_ORIG(XGRPH_LinkVertexFragments));
namespace {
constexpr uint32_t kFragments=32,kInstructions=136,kRecords=128,kBudget=1024*1024;
struct LinkCapture {
    std::array<uint32_t,6> args{};
    uint32_t count=0,capacity=UINT32_MAX;
    std::vector<std::vector<uint32_t>> fragments;
};
bool Accessible(uint32_t va,uint32_t size,bool write=false) {
    if (!va || !size || uint64_t(va)+size>UINT64_C(0x100000000)) return false;
    auto* at=static_cast<uint8_t*>(kernel::HostPtr(va));
    auto* end=at+size;
    while(at<end) {
        MEMORY_BASIC_INFORMATION m{};
        if(!VirtualQuery(at,&m,sizeof(m)) || m.State!=MEM_COMMIT || (m.Protect&PAGE_GUARD)) return false;
        const auto p=m.Protect&0xff;
        if(write) {if(p!=PAGE_READWRITE && p!=PAGE_WRITECOPY && p!=PAGE_EXECUTE_READWRITE && p!=PAGE_EXECUTE_WRITECOPY) return false;}
        else if(p!=PAGE_READONLY && p!=PAGE_READWRITE && p!=PAGE_WRITECOPY && p!=PAGE_EXECUTE_READ && p!=PAGE_EXECUTE_READWRITE && p!=PAGE_EXECUTE_WRITECOPY) return false;
        auto* next=static_cast<uint8_t*>(m.BaseAddress)+m.RegionSize;
        if(next<=at) return false;
        at=next<end?next:end;
    }
    return true;
}
bool Readable(uint32_t va,uint32_t size) {return Accessible(va,size);}
struct LinkSpan {uint32_t address,bytes;};
std::optional<LinkSpan> LinkMemorySpan(uint32_t address,uint32_t bytes){
    const auto first=temp_recomp::Normalize64MiBAddressSpan(address,bytes,[](uint32_t va){return mem::PhysicalFromVirtualInline(va);});
    if(!first)return {};return LinkSpan{*first,bytes};
}
bool LinkSpanOverlap(LinkSpan a,LinkSpan b){return uint64_t(a.address)+a.bytes>b.address&&uint64_t(b.address)+b.bytes>a.address;}
// Stack descriptors are borrowed only during this call. Normalize physical
// aliases before any output write,including the insufficient-capacity result.
bool NativeLink(X86Context& ctx,uint32_t& result,const char** reason=nullptr) {
    auto reject=[&](const char* why){if(reason)*reason=why;return false;};
    const auto frame=LinkMemorySpan(ctx.esp,28);
    if(!frame||!Readable(ctx.esp,28))return reject("argument frame");
    kernel::Args a{ctx};std::array<uint32_t,6> args{};for(int i=0;i<6;++i)args[i]=a[i];
    const uint32_t n=args[4];
    if(!n||n>kFragments||(args[3]&3)||!Readable(args[3],n*4))return reject("fragment table");
    const auto table=LinkMemorySpan(args[3],n*4);if(!table)return reject("fragment table mapping");
    std::array<temp_recomp::VertexFragment,kFragments> fragments{};
    std::array<LinkSpan,kFragments> source_spans{};uint32_t count=0;
    for(uint32_t i=0;i<n;++i){
        const uint32_t p=kernel::R32(args[3]+4*i);
        if((p&3)||!Readable(p,4))return reject("fragment header memory");
        const uint32_t h=kernel::R32(p),size=h>>16;
        if((h&0xffff)!=0x2078||!size||size>kInstructions-count)return reject("fragment type or instruction count");
        const uint32_t bytes=4+16*size;const auto span=LinkMemorySpan(p,bytes);
        if(!span||!Readable(p,bytes))return reject("fragment program memory");
        count+=size;source_spans[i]=*span;
        fragments[i].program={static_cast<const uint32_t*>(kernel::HostPtr(p)),1+4*size};
    }
    auto input_alias=[&](LinkSpan output){
        if(LinkSpanOverlap(output,*frame)||LinkSpanOverlap(output,*table))return true;
        for(uint32_t i=0;i<n;++i)if(LinkSpanOverlap(output,source_spans[i]))return true;
        return false;
    };
    const uint32_t required=4+16*count;std::optional<LinkSpan> capacity;
    if(args[1]){
        if((args[1]&3)||!Accessible(args[1],4,true))return reject("capacity output memory");
        capacity=LinkMemorySpan(args[1],4);if(!capacity)return reject("capacity output mapping");
        if(kernel::R32(args[1])<required){
            if(input_alias(*capacity))return reject("capacity output aliases input");
            kernel::W32(args[1],required);result=1;return true;
        }
    }
    if((args[0]&3)||!Accessible(args[0],required,true))return reject("program output memory");
    const auto output=LinkMemorySpan(args[0],required);
    if(!output||input_alias(*output))return reject("program output aliases input");
    if(capacity&&LinkSpanOverlap(*output,*capacity))return reject("program output aliases capacity");
    if(args[2]){
        if((args[2]&3)||!Accessible(args[2],4,true))return reject("instruction output memory");
        const auto instructions=LinkMemorySpan(args[2],4);
        if(!instructions||input_alias(*instructions)||LinkSpanOverlap(*instructions,*output))return reject("instruction output aliases input or program");
    }
    auto* destination=static_cast<uint32_t*>(kernel::HostPtr(args[0]));
    const auto linked=temp_recomp::LinkVertexFragments({fragments.data(),n},{destination,1+4*count});
    if(linked.status!=temp_recomp::VertexLinkStatus::Linked)return reject("fragment core admission");
    if(args[2])kernel::W32(args[2],linked.instructions);
    result=0;return true;
}
const std::filesystem::path& CaptureDirectory() {
    static const std::filesystem::path dir=[] {
        const wchar_t* value=_wgetenv(L"TEMP_RECOMP_VERTEX_LINK_CAPTURE");
        if(!value || !*value) return std::filesystem::path{};
        try {
            std::filesystem::path p(value);std::error_code error;
            std::filesystem::create_directories(p,error);
            return error?std::filesystem::path{}:p;
        } catch(...) { return std::filesystem::path{}; }
    }();
    return dir;
}
bool CaptureInputs(X86Context& ctx,LinkCapture& out) {
    if(!Readable(ctx.esp,28)) return false;
    const kernel::Args a{ctx};for(int i=0;i<6;++i)out.args[i]=a[i];
    if(!out.args[4] || out.args[4]>kFragments || !Readable(out.args[3],out.args[4]*4)) return false;
    if(out.args[1]) {if(!Readable(out.args[1],4)) return false;out.capacity=kernel::R32(out.args[1]);}
    if(out.args[2] && !Readable(out.args[2],4)) return false;
    for(uint32_t i=0;i<out.args[4];++i) {
        uint32_t p=kernel::R32(out.args[3]+i*4);
        if(!Readable(p,4)) return false;
        uint32_t n=kernel::R32(p)>>16;
        if(!n || n>kInstructions-out.count || !Readable(p,4+n*16)) return false;
        out.count+=n;out.fragments.emplace_back(1+n*4);
        std::memcpy(out.fragments.back().data(),kernel::HostPtr(p),4+n*16);
    }
    return true;
}
void CaptureResult(const LinkCapture& in,uint32_t result,uint64_t ns,bool native) {
    std::vector<uint32_t> output;
    if(result==0 && Readable(in.args[0],4+in.count*16)) {
        uint32_t count=kernel::R32(in.args[0])>>16;
        if(count>in.count) return;
        output.resize(1+in.count*4);std::memcpy(output.data(),kernel::HostPtr(in.args[0]),output.size()*4);
    }
    uint32_t after=UINT32_MAX,returned=UINT32_MAX;
    if(in.args[1] && Readable(in.args[1],4)) after=kernel::R32(in.args[1]);
    if(in.args[2] && Readable(in.args[2],4)) returned=kernel::R32(in.args[2]);
    std::vector<uint8_t> bytes{'T','V','L','I','N','K','0','1'};
    auto append=[&](const void* data,size_t size) {if(!size)return;auto* p=static_cast<const uint8_t*>(data);bytes.insert(bytes.end(),p,p+size);};
    auto word=[&](uint32_t value) {append(&value,4);};
    for(uint32_t v:{in.args[5],uint32_t(in.fragments.size()),in.count,result,in.capacity,after,returned,uint32_t(output.size()),native?1u:0u})word(v);
    append(&ns,8);
    for(const auto& p:in.fragments) {word(uint32_t(p.size()));append(p.data(),p.size()*4);}
    append(output.data(),output.size()*4);
    static std::mutex lock;static uint32_t used=0,records=0;
    std::lock_guard guard(lock);
    if(records>=kRecords || bytes.size()>kBudget-used) return;
    wchar_t name[40];swprintf_s(name,L"link-%04u.bin",records++);
    auto path=CaptureDirectory()/name;
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE) return;
    DWORD written=0;bool ok=WriteFile(file,bytes.data(),DWORD(bytes.size()),&written,nullptr) && written==bytes.size();CloseHandle(file);
    used+=uint32_t(bytes.size());
    LOGR("vertex link capture%s: %u fragments %u input instructions | result %u | %u bytes | %llu ns%s",native?" NATIVE":" ORIGINAL",in.args[4],in.count,result,unsigned(bytes.size()),static_cast<unsigned long long>(ns),ok?"":" INCOMPLETE");
}
} // namespace

X86_FUNC(GUEST(XGRPH_LinkVertexFragments)) {
    const auto policy=temp_recomp::RuntimeVertexLinkPolicy();
    const bool recording=!CaptureDirectory().empty();
    LinkCapture capture;bool valid=false;
    if(recording)try {valid=CaptureInputs(ctx,capture);} catch(...) {LOG_FIRST(1,"vertex link capture: input snapshot unavailable");}
    const auto begin=recording?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    bool native=false;uint32_t result=0;
    if(policy==temp_recomp::VertexLinkPolicy::NativeRequired) {
        TEMP_XBE_ZONE("Native vertex fragment link");
        const char* reason="unknown admission";native=NativeLink(ctx,result,&reason);
        if(!native)throw std::runtime_error(std::string("Native-only vertex fragment link is unsupported: ")+reason);
        LOG_FIRST(1,"native-only vertex fragment linking active;original fallback disabled");
        kernel::Return(ctx,result,6);
    } else {
        TEMP_XBE_ZONE("Original vertex fragment link");
        GUEST_ORIG(XGRPH_LinkVertexFragments)(ctx,base);
    }
    if(recording&&valid) {
        const auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        try {CaptureResult(capture,ctx.eax,ns,native);} catch(...) {LOG_FIRST(1,"vertex link capture: output snapshot unavailable");}
    }
}
#endif
