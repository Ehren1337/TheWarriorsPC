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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/audio_stream_3925.inc.
// Older CPU pool objects retain their original constructors, reference counts,
// parent list and destructor. Only the hardware stream boundary uses the mixer.
#if XDK_DSound_RecordVersion == 3925
namespace {
uint32_t ProcessStream3925(Voice& voice,uint32_t packet) {
    if(voice.packets.size()>=voice.max_packets)return 0x88780032u;
    Packet input;
    {
        mem::BackingLease lease;
        if(!packet||!lease.Contains(packet,24))
            throw std::invalid_argument("Unmapped older 24-byte audio packet");
        // The sixth word points to an absolute or relative start time. Until
        // native scheduling is qualified, reject it rather than start early.
        if(R32(packet+20))throw std::invalid_argument("Older timestamped audio packets are not qualified");
        input={R32(packet),R32(packet+4),R32(packet+8),R32(packet+12),R32(packet+16)};
        if((input.size&&(!input.data||!lease.Contains(input.data,input.size)))||
           (input.completed_ptr&&!lease.Contains(input.completed_ptr,4))||
           (input.status_ptr&&!lease.Contains(input.status_ptr,4)))
            throw std::invalid_argument("Unmapped older audio packet storage/status");
        const auto aliases_header=[&](uint32_t address){return address&&uint64_t(address)<uint64_t(packet)+24&&uint64_t(address)+4>packet;};
        if(aliases_header(input.completed_ptr)||aliases_header(input.status_ptr))
            throw std::invalid_argument("Older audio packet header/status alias is not qualified");
        if(input.size%voice.align)throw std::invalid_argument("Unaligned older audio packet");
    }
    voice.packets.push_back(std::move(input));
    if(input.completed_ptr)W32(input.completed_ptr,0);
    if(input.status_ptr)W32(input.status_ptr,kPacketPending);
    voice.active=true;voice.ending=false;
    return 0;
}
}

HLE_STDCALL(TEMP_DSoundStreamInitialize, 2) {
    const auto object=a[0],desc=a[1];Voice voice;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    {
        mem::BackingLease lease;
        if(!lease.Contains(object,40)||!lease.Contains(desc,24))
            throw std::invalid_argument("Unmapped older stream constructor/descriptor");
        const auto parent=R32(object+20);
        if(R32(object+8)!=1||!parent||parent>UINT32_MAX-8||g_ds!=parent+8||
           !lease.Contains(SYM(DSound_DeviceSingleton),4)||R32(SYM(DSound_DeviceSingleton))!=parent||
           R32(object+24)||R32(object+28)||R32(object+32)||R32(object+36)||g_voices.count(object))
            throw std::invalid_argument("Older audio stream is not a fresh original constructor");
        voice.obj=object;voice.stream=voice.original_stream=true;
        voice.creation_flags=R32(desc);voice.max_packets=R32(desc+4);
        if(voice.creation_flags&0x40782010u)
            throw std::invalid_argument("Older spatial/mix-input/effect stream class is not qualified");
        const auto format=R32(desc+8);
        if(!format||!lease.Contains(format,16))throw std::invalid_argument("Unmapped older stream wave format");
        voice.tag=R16(format);voice.channels=R16(format+2);voice.rate=R32(format+4);
        voice.align=R16(format+12);voice.bits=R16(format+14);
        if(!voice.rate||voice.channels<1||voice.channels>2)
            throw std::invalid_argument("Unsupported older stream wave channel/rate layout");
        if(voice.tag==1){
            if((voice.bits!=8&&voice.bits!=16)||voice.align!=voice.channels*(voice.bits/8)||
               uint64_t(voice.rate)*voice.align!=R32(format+8))
                throw std::invalid_argument("Unsupported older stream PCM wave layout");
        }else if(voice.tag==0x69){
            if(!lease.Contains(format,20)||voice.bits!=4||voice.align!=36*voice.channels||
               R16(format+16)!=2||R16(format+18)!=64)
                throw std::invalid_argument("Unsupported older stream Xbox ADPCM wave layout");
        }else throw std::invalid_argument("Unsupported older stream wave codec");
        voice.callback=R32(desc+12);voice.context=R32(desc+16);
    }
    voice.headroom_mb=600;
    const auto csr=_mm_getcsr();voice.headroom=DefaultHeadroom(voice.creation_flags);_mm_setcsr(csr);
    SetBufferBins3925(voice,R32(desc+20));
    voice.freq=kernel::CallGuest(ctx,SYM(TEMP_DSoundFrequencyPitch),&voice.rate,1);voice.pitch_mode=true;
    try {
        if(!g_voices.emplace(object,std::move(voice)).second)
            throw std::logic_error("Older native stream identity reused");
    }catch(const std::bad_alloc&){return 0x8007000eu;}
    return 0;
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundStreamDestroy));
X86_FUNC(GUEST(TEMP_DSoundStreamDestroy)) {
    TEMP_XBE_HLE_ZONE("TEMP_DSoundStreamDestroy");
    if(ctx.ecx<4)throw std::invalid_argument("Invalid older stream destructor interface");
    std::vector<Done> flushed;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        auto it=g_voices.find(ctx.ecx-4);
        if(it!=g_voices.end()&&it->second.original_stream){
            if(it->second.refs!=1||it->second.output)
                throw std::invalid_argument("Older routed stream destruction needs original owner references");
            FlushStream(it->second);g_voices.erase(it);flushed.swap(t_flushed);
        }
    }
    const auto original=ctx;
    Run(ctx,flushed);
    ctx=original;
    GUEST_ORIG(TEMP_DSoundStreamDestroy)(ctx,base);
}

// These are base-voice methods, shared by original buffers and streams. Their
// source this pointer is the secondary interface, not the public XMO pointer.
#define OLD_VOICE_METHOD(name,nargs,body) \
    HLE_STDCALL(TEMP_DSoundVoice##name, nargs) { \
        std::lock_guard<std::recursive_mutex> lock(g_lock); \
        auto* voice=FindNativeVoice(a[0]); \
        if(!voice||(!voice->original_buffer&&!voice->original_stream)) \
            throw std::invalid_argument("Unowned older native audio base voice"); \
        body;return 0; \
    }
OLD_VOICE_METHOD(Frequency,2, const auto hz=a[1]?a[1]:voice->rate;voice->freq=kernel::CallGuest(ctx,SYM(TEMP_DSoundFrequencyPitch),&hz,1);voice->pitch_mode=true)
OLD_VOICE_METHOD(Volume,2, voice->volume_mb=int32_t(a[1]);PublishGpSpatialVolume(ctx,*voice))
OLD_VOICE_METHOD(Headroom,2, voice->headroom_mb=a[1];PublishGpSpatialVolume(ctx,*voice))
OLD_VOICE_METHOD(MixBins,2, SetBufferBins3925(*voice,a[1]))
OLD_VOICE_METHOD(MixBinVolumes,3, SetBufferBinVolumes3925(*voice,a[1],a[2]);PublishGpSpatialVolume(ctx,*voice))
#undef OLD_VOICE_METHOD
#endif
