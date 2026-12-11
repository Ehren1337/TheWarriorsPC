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

// Exceptions dispatch like NT on x86: each handler of the fs:[0] chain is called (record, frame, context,
// dispatcher context) until one returns ExceptionContinueExecution. A C++ catch never returns: the CRT jumps to the
// continuation, which unwinds the host stack (X86Resume).
namespace {
constexpr uint32_t kContextBytes = 0x400, kUnwinding = 2, kExitUnwind = 4, kContinueExecution = 0;

void TraceGuestException(const char*operation,X86Context&ctx,uint32_t record,uint32_t target=0){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_EXCEPTIONS");return v&&std::strcmp(v,"1")==0;}();
    static std::atomic<unsigned>count{0};
    if(!enabled||count.fetch_add(1,std::memory_order_relaxed)>=32)return;
    mem::BackingLease lease;
    auto word=[&](uint32_t at){return lease.Contains(at,4)?R32(at):0xffffffffu;};
    LOGR("guest exception trace: %s record %08X code %08X flags %08X source %08X target %08X caller %08X fs %08X head %08X",
        operation,record,word(record),word(record+4),word(record+12),target,word(ctx.esp),ctx.fs_base,word(ctx.fs_base));
    if(word(record)==0xe06d7363u&&word(record+16)>=3){
        const auto object=word(record+24),info=word(record+28),types=word(info+12),type=word(types+4),descriptor=word(type+4);
        char name[192]{};unsigned used=0;
        for(;used+1<sizeof(name)&&uint64_t(descriptor)+8+used<=UINT32_MAX;++used){
            const auto at=descriptor+8+used;if(!lease.Contains(at,1))break;
            const char c=*static_cast<const char*>(HostPtr(at));if(!c||c<32||c>126)break;name[used]=c;
        }
        const auto object_size=word(type+20);
        LOGR("guest c++ metadata: object %08X throw_info %08X type %s size %u first_words %08X %08X",
            object,info,name,object_size,object_size>=4?word(object):0,object_size>=8?word(object+4):0);
        for(unsigned field=0;object&&object_size<=4096&&field<std::min(8u,object_size/4);++field){
            const auto pointer=word(object+field*4);
            for(unsigned width:{1u,2u}){
                char text[160]{};unsigned length=0,letters=0;
                for(;length+1<sizeof(text)&&uint64_t(pointer)+length*width+width<=0x100000000ull;++length){
                    const auto at=pointer+length*width;if(!lease.Contains(at,width))break;
                    uint16_t c=0;std::memcpy(&c,HostPtr(at),width);if(!c)break;
                    if(c<32||c>126){length=0;break;}
                    text[length]=char(c);letters+=(c>='A'&&c<='Z')||(c>='a'&&c<='z');
                }
                if(length>=8&&letters>=4)LOGR("guest exception text candidate: field %u pointer %08X width %u text %.*s",field,pointer,width,int(length),text);
            }
        }
    }
    LOGR("guest exception registers: eax %08X ecx %08X edx %08X ebx %08X esi %08X edi %08X ebp %08X esp %08X",
        ctx.eax,ctx.ecx,ctx.edx,ctx.ebx,ctx.esi,ctx.edi,ctx.ebp,ctx.esp);
    unsigned texts=0;
    auto text_at=[&](uint32_t pointer){
        if(texts>=8)return;
        char text[160]{};unsigned length=0,letters=0;bool terminated=false;
        for(;length+1<sizeof(text)&&uint64_t(pointer)+length<=UINT32_MAX;++length){
            const auto at=pointer+length;if(!lease.Contains(at,1))break;
            const uint8_t c=*static_cast<const uint8_t*>(HostPtr(at));
            if(!c){terminated=true;break;}
            if(c<32||c>126){length=0;break;}
            text[length]=char(c);letters+=(c>='A'&&c<='Z')||(c>='a'&&c<='z');
        }
        if(terminated&&length>=8&&letters>=4){
            LOGR("guest exception record text candidate: address %08X text %.*s",pointer,int(length),text);++texts;
        }
    };
    for(auto reg:{ctx.eax,ctx.ecx,ctx.edx,ctx.ebx,ctx.esi,ctx.edi,ctx.ebp})
        for(unsigned offset:{0u,4u,8u,16u})if(uint64_t(reg)+offset<=UINT32_MAX)text_at(reg+offset);
    uint32_t stack_frame=ctx.ebp;
    for(unsigned depth=0;depth<3&&stack_frame>=ctx.esp&&uint64_t(stack_frame)<=uint64_t(ctx.esp)+4096;++depth){
        for(int offset=-64;offset<=32;offset+=4){
            const int64_t at=int64_t(stack_frame)+offset;
            if(at<0||at+4>0x100000000ll||!lease.Contains(uint32_t(at),4))continue;
            const auto pointer=word(uint32_t(at));text_at(pointer);
            if(uint64_t(pointer)+16<=UINT32_MAX)text_at(pointer+16);
        }
        const auto next=word(stack_frame);if(next<=stack_frame)break;stack_frame=next;
    }
    unsigned code_candidates=0;
    for(unsigned offset=0;offset<256&&code_candidates<12;++offset){
        const uint64_t at=uint64_t(ctx.esp)+offset*4;
        if(at+4>0x100000000ull||!lease.Contains(uint32_t(at),4))break;
        const auto candidate=word(uint32_t(at));
        if(candidate>=X86CodeBase&&candidate<X86CodeEnd){
            LOGR("guest exception stack code candidate: esp+%03X value %08X",offset*4,candidate);
            ++code_candidates;
        }
    }
    uint32_t frame=word(ctx.fs_base);
    for(unsigned n=0;n<4&&frame&&frame!=0xffffffffu&&lease.Contains(frame,16);++n){
        LOGR("guest exception frame: %08X next %08X handler %08X word2 %08X word3 %08X",frame,word(frame),word(frame+4),word(frame+8),word(frame+12));
        frame=word(frame);
    }
}


uint32_t CallHandler(X86Context& ctx, uint32_t rec, uint32_t frame, uint32_t scratch) {
    return CallGuest(ctx, R32(frame + 4), {rec, frame, scratch, scratch + kContextBytes - 8});
}
}  // namespace

KERNEL_EXPORT(302, RtlRaiseException, 1) {
    uint32_t rec = a[0];
    TraceGuestException("raise",ctx,rec);
    std::string text;
    // a C++ throw carrying a wide string: the text
    if (R32(rec) == 0xE06D7363 && R32(rec + 16) >= 2 && mem::IsCommitted(R32(rec + 24))) {
        for (uint32_t p = R32(R32(rec + 24)), n = 0; mem::IsCommitted(p) && n < 256; n++, p += 2) {
            uint16_t c = R16(p);
            if (!c) break;
            text += c < 0x80 ? char(c) : '?';
        }
        LOG_FIRST(64, "c++ throw: %s", text.c_str());
    }
    uint32_t esp = ctx.esp;
    ctx.esp = (ctx.esp - kContextBytes) & ~15u;
    uint32_t scratch = ctx.esp;
    std::memset(HostPtr(scratch), 0, kContextBytes);
    for (uint32_t frame = R32(ctx.fs_base); frame && frame != 0xFFFFFFFF; frame = R32(frame)) {
        if (CallHandler(ctx, rec, frame, scratch) == kContinueExecution) {
            ctx.esp = esp;
            return 0;
        }
    }
    ctx.esp = esp;
    LOGE("RtlRaiseException code %08X flags %X address %08X params %u, not handled", R32(rec), R32(rec + 4), R32(rec + 12),
         R32(rec + 16));
    for (uint32_t i = 0; i < std::min<uint32_t>(R32(rec + 16), 4); i++) LOGE("  param %u = %08X", i, R32(rec + 20 + i * 4));
    if (!text.empty()) LOGE("  thrown: %s", text.c_str());
    x86_trap(ctx, R32(ctx.esp), "guest raised an exception");
}

// RtlUnwind(target frame, target ip, record, return value): the handlers of the frames above the target run with
// the unwinding flag (destructors), each frame leaving the chain after its handler
KERNEL_EXPORT(312, RtlUnwind, 4) {
    uint32_t target = a[0], rec = a[2];
    TraceGuestException("unwind",ctx,rec,target);
    uint32_t esp = ctx.esp;
    ctx.esp = (ctx.esp - kContextBytes - 0x60) & ~15u;
    uint32_t scratch = ctx.esp;
    std::memset(HostPtr(scratch), 0, kContextBytes + 0x60);
    if (!rec) {
        rec = scratch + kContextBytes;
        W32(rec, 0xC0000027);  // STATUS_UNWIND
    }
    W32(rec + 4, R32(rec + 4) | kUnwinding | (target ? 0 : kExitUnwind));
    for (uint32_t frame = R32(ctx.fs_base); frame && frame != 0xFFFFFFFF && frame != target; frame = R32(ctx.fs_base)) {
        CallHandler(ctx, rec, frame, scratch);
        W32(ctx.fs_base, R32(frame));
    }
    ctx.esp = esp;
    return a[3];
}

KERNEL_EXPORT(26, ExRaiseException, 1) { return kimpl_RtlRaiseException(ctx, a); }

KERNEL_EXPORT(95, KeBugCheck, 1) {
    LOGE("KeBugCheck %08X", a[0]);
    x86_trap(ctx, R32(ctx.esp), "KeBugCheck");
}

KERNEL_EXPORT(96, KeBugCheckEx, 5) {
    LOGE("KeBugCheckEx %08X parameters %08X %08X %08X %08X", a[0], a[1], a[2], a[3], a[4]);
    x86_trap(ctx, R32(ctx.esp), "KeBugCheckEx");
}
