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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/audio_buffer_3925.inc.
#if XDK_DSound_RecordVersion == 3925
namespace {
void SetBufferBins3925(Voice&voice,uint32_t mask){
    if(!mask){
        mem::BackingLease lease;
        const auto entry=SYM(DSound_DefaultMixMasks)+voice.channels*4;
        if(!lease.Contains(entry,4))throw std::invalid_argument("Unmapped older default mix mask");
        mask=R32(entry);
    }
    // These are speaker sends. Effect sends need their actual DSP consumer.
    if(mask&~0x3fu)throw std::invalid_argument("Older audio effect-send mix mask is unsupported");
    voice.nbins=0;voice.bins_explicit=true;
    for(unsigned bin=0;bin<6;++bin)if(mask&(1u<<bin)){
        voice.bin[voice.nbins++]=uint8_t(bin);
    }
}
void SetBufferBinVolumes3925(Voice&voice,uint32_t mask,uint32_t values){
    if((!voice.original_buffer&&!voice.original_stream)||mask&~0x3fu)
        throw std::invalid_argument("Unsupported older audio bin-volume owner/send mask");
    mem::BackingLease lease;
    const auto count=std::popcount(mask);
    if(values&&count&&!lease.Contains(values,uint32_t(count)*4))
        throw std::invalid_argument("Unmapped older packed bin-volume array");
    // The original advances the destination only for an active send,but the
    // input only for a requested send. Preserve inactive-bit aliases and the
    // retained packed slots across subsequent SetMixBins changes.
    unsigned slot=0,input=0;
    for(unsigned bin=0;bin<6;++bin){
        if(mask&(1u<<bin))voice.bin_mb[slot]=values?int32_t(R32(values+4*input++)):0;
        if(slot<voice.nbins&&voice.bin[slot]==bin)++slot;
    }
}
uint32_t SetBufferData3925(Voice&voice,uint32_t data,uint32_t bytes){
    if(voice.data==data&&voice.bytes==bytes)return 0;
    {
        mem::BackingLease lease;
        if(data&&bytes&&!lease.Contains(data,bytes))
            throw std::invalid_argument("Unmapped older audio source data");
        if(data&&voice.owned&&uint64_t(data)>=voice.owned&&
           uint64_t(data)<uint64_t(voice.owned)+voice.bytes)
            throw std::invalid_argument("Older audio data rebind aliases released owned storage");
    }
    return temp_recomp::ReplaceLegacyAudioBuffer(voice,data,bytes,
        [&]{voice.adpcm.Invalidate();},[](uint32_t size){return mem::AllocSystem(size);},
        mem::FreeSystem,mem::FreeContiguous);
}
uint32_t BufferPlayCursor3925(const Voice&voice){
    if(!voice.playing)return voice.resume_frame; // Original retained BYTE offset.
    const auto csr=_mm_getcsr(); // The original cursor path uses only integer CPU arithmetic.
    double position=voice.pos;
    if(voice.looping){
        const auto start=FramesOf(voice,voice.loop_start),end=FramesOf(voice,voice.loop_start+voice.loop_len);
        if(end>start&&position>=end)position=start+std::fmod(position-start,double(end-start));
    }
    // The original reads a 24-bit sample cursor from the active voice.
    const auto result=BytesOf(voice,uint32_t(position)&0xffffffu);
    _mm_setcsr(csr);return result;
}
uint32_t BufferWriteCursor3925(const Voice&voice,uint32_t play){
    if(!voice.playing)return play;
    if(!voice.bytes)throw std::invalid_argument("Older active write cursor requires buffer storage");
    const auto write=play+std::max<uint32_t>(BytesOf(voice,32),voice.align);
    // Preserve the source's absolute-byte modulo,including nonzero loop starts.
    if(voice.looping&&play>=voice.loop_start&&play<voice.loop_start+voice.loop_len)
        return voice.loop_start+write%voice.loop_len;
    return write%voice.bytes;
}
void GetBufferPosition3925(const Voice&voice,uint32_t play_out,uint32_t write_out){
    mem::BackingLease lease;
    if((play_out&&!lease.Contains(play_out,4))||(write_out&&!lease.Contains(write_out,4)))
        throw std::invalid_argument("Unmapped older cursor output");
    const auto play=BufferPlayCursor3925(voice);
    const auto write=write_out?BufferWriteCursor3925(voice,play):0;
    if(play_out)W32(play_out,play);
    if(write_out)W32(write_out,write);
}
void SetBufferPosition3925(Voice&voice,uint32_t bytes){
    if(!voice.playing){voice.resume_frame=bytes;return;}
    if(voice.looping&&bytes>=voice.loop_start+voice.loop_len)voice.looping=false;
    voice.pos=FramesOf(voice,bytes);voice.adpcm.Invalidate();
}
void LockBuffer3925(Voice&voice,const Args&a){
    const auto offset=(a[7]&1)?BufferWriteCursor3925(voice,BufferPlayCursor3925(voice)):a[1];
    const auto bytes=(a[7]&2)?voice.bytes:a[2];
    if(offset>voice.bytes||bytes>voice.bytes)
        throw std::invalid_argument("Older buffer lock exceeds its logical storage");
    const auto first=std::min(bytes,voice.bytes-offset);
    mem::BackingLease lease;
    if(!a[3]||!a[4]||!lease.Contains(a[3],4)||!lease.Contains(a[4],4)||
       (a[5]&&a[6]&&(!lease.Contains(a[5],4)||!lease.Contains(a[6],4))))
        throw std::invalid_argument("Unmapped older buffer lock outputs");
    if((first&&(uint64_t(voice.data)+offset>UINT32_MAX||!lease.Contains(voice.data+offset,first)))||
       (bytes>first&&!lease.Contains(voice.data,bytes-first)))
        throw std::invalid_argument("Unmapped older locked storage");
    W32(a[3],voice.data+offset);W32(a[4],first);
    if(a[5]&&a[6]){
        if(first<bytes){W32(a[5],voice.data);W32(a[6],bytes-R32(a[4]));}
        else{W32(a[5],0);W32(a[6],0);}
    }
}
}

HLE_STDCALL(TEMP_DSoundBufferInitialize, 2) {
    const auto buffer=a[0],desc=a[1];Voice voice;
    std::lock_guard<std::recursive_mutex>lock(g_lock);
    {
        mem::BackingLease lease;
        if(!lease.Contains(buffer,48)||!lease.Contains(desc,24))
            throw std::invalid_argument("Unmapped older audio buffer constructor/descriptor");
        const auto parent=R32(buffer+16);
        if(buffer>UINT32_MAX-28||R32(buffer+4)!=1||!parent||g_ds!=parent+8||
           !lease.Contains(SYM(DSound_DeviceSingleton),4)||R32(SYM(DSound_DeviceSingleton))!=parent||
           R32(buffer+20)||R32(buffer+24)||R32(buffer+28)||R32(buffer+32)||R32(buffer+36)||
           g_voices.count(buffer+28))
            throw std::invalid_argument("Older audio buffer is not a fresh original constructor");
        if(R32(desc)!=24)throw std::invalid_argument("Unsupported older audio descriptor size");
        voice.obj=buffer+28;voice.original_buffer=true;voice.creation_flags=R32(desc+4);
        if(voice.creation_flags&0x782010u)
            throw std::invalid_argument("Older spatial/mix-input/effect voice class is not qualified");
        const auto format=R32(desc+12);
        if(!format||!lease.Contains(format,16))throw std::invalid_argument("Unmapped older wave format");
        voice.tag=R16(format);voice.channels=R16(format+2);voice.rate=R32(format+4);
        voice.align=R16(format+12);voice.bits=R16(format+14);
        if(!voice.rate||voice.channels<1||voice.channels>2)
            throw std::invalid_argument("Unsupported older wave channel/rate layout");
        if(voice.tag==1){
            if((voice.bits!=8&&voice.bits!=16)||voice.align!=voice.channels*(voice.bits/8)||
               uint64_t(voice.rate)*voice.align!=R32(format+8))
                throw std::invalid_argument("Unsupported older PCM wave layout");
        }else if(voice.tag==0x69){
            if(!lease.Contains(format,20)||voice.bits!=4||voice.align!=36*voice.channels||
               R16(format+16)!=2||R16(format+18)!=64)
                throw std::invalid_argument("Unsupported older Xbox ADPCM wave layout");
        }else throw std::invalid_argument("Unsupported older wave codec");
    }
    const auto csr=_mm_getcsr();voice.headroom=DefaultHeadroom(voice.creation_flags);_mm_setcsr(csr);
    voice.headroom_mb=600;
    SetBufferBins3925(voice,R32(desc+16));
    voice.freq=kernel::CallGuest(ctx,SYM(TEMP_DSoundFrequencyPitch),&voice.rate,1);voice.pitch_mode=true;
    const auto result=SetBufferData3925(voice,0,R32(desc+8));if(result)return result;
    try{
        if(!g_voices.emplace(voice.obj,std::move(voice)).second)
            throw std::logic_error("Older native audio buffer identity reused");
    }catch(const std::bad_alloc&){if(voice.owned)mem::FreeSystem(voice.owned);return 0x8007000eu;}
    catch(...){if(voice.owned)mem::FreeSystem(voice.owned);throw;}
    return 0;
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundBufferDestroy));
X86_FUNC(GUEST(TEMP_DSoundBufferDestroy)) {
    // Mandatory reviewed ABI: ECX=this,one stack deleting flag. Original
    // software refcount reaches this while holding its own recursive lock.
    TEMP_XBE_HLE_ZONE("TEMP_DSoundBufferDestroy");
    if(ctx.ecx>UINT32_MAX-28)throw std::invalid_argument("Invalid older audio buffer destructor base");
    {
        std::lock_guard<std::recursive_mutex>lock(g_lock);
        const auto object=ctx.ecx+28;auto it=g_voices.find(object);
        if(it!=g_voices.end()&&it->second.original_buffer){
            const auto&voice=it->second;
            if(voice.refs!=1||voice.output)
                throw std::invalid_argument("Older routed buffer destruction needs original owner references");
            temp_recomp::ReleaseAudioBufferStorage(voice,mem::FreeSystem,mem::FreeContiguous);
            g_voices.erase(it);
        }
    }
    // Detach the source list,drop its parent and free the CPU pool base through
    // the unchanged destructor;the public interface is not that allocation.
    GUEST_ORIG(TEMP_DSoundBufferDestroy)(ctx,base);
}
#endif
