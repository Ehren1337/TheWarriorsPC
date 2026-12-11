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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/audio_device_3925.inc.
// The original public creator,allocator,constructor,locks and reference-count
// code remain CPU code. Only hardware initialization and the owned native
// silent-loop buffer's release cross into the host mixer.
#if XDK_DSound_RecordVersion == 3925
HLE_STDCALL(TEMP_DSoundDeviceInitialize, 1) {
    XDK_REQUIRE("dsound",XDK_DATA(DSound_DeviceSingleton),XDK_DATA(DSound_DefaultFormat),
        XDK_DATA(DSound_DefaultSilentData));
    if constexpr(!HAS_TEMP_DSoundDeviceRetain||!HAS_TEMP_DSoundDeviceDrop)
        throw std::logic_error("Older native audio requires original device reference helpers");
    const auto device=a[0];
#if TEMP_RECOMP_AUDIO_GP
    LOGI("dsound: initializing older device %08x for GP effects", device);
#endif
    std::lock_guard<std::recursive_mutex>lock(g_lock);
    {
        mem::BackingLease lease;
        if(!lease.Contains(SYM(DSound_DeviceSingleton),4)||!lease.Contains(device,28)||
           !lease.Contains(SYM(DSound_DefaultFormat),18)||!lease.Contains(SYM(DSound_DefaultSilentData),64))
            throw std::invalid_argument("Unmapped older audio initialization context");
        if(g_ds||R32(SYM(DSound_DeviceSingleton))!=device||R32(device+4)!=1||
           R32(device+8)||R32(device+12)||R32(device+16)||R32(device+20)||R32(device+24))
            throw std::invalid_argument("Older audio device is not a fresh original constructor");
        const auto format=SYM(DSound_DefaultFormat);
        if(R16(format)!=1||R16(format+2)!=1||R32(format+4)!=48000||R32(format+8)!=96000||
           R16(format+12)!=2||R16(format+14)!=16||R16(format+16))
            throw std::invalid_argument("Unsupported older initial audio format");
        const auto*data=static_cast<const uint8_t*>(HostPtr(SYM(DSound_DefaultSilentData)));
        if(std::any_of(data,data+64,[](uint8_t b){return b!=0;}))
            throw std::invalid_argument("Unsupported non-silent older initial audio buffer");
    }
    try {Start();}catch(const audio::OutputError&e){return e.status;}
#if TEMP_RECOMP_AUDIO_GP
    std::unique_ptr<GpListener3925> listener;
    try {
        listener = std::make_unique<GpListener3925>();
        listener->Construct(ctx);
    } catch (const std::bad_alloc&) {
        return 0x8007000eu;
    }
#endif
    const auto object=mem::AllocSystem(0x40);if(!object)return 0x8007000eu;
    try {
        std::memset(HostPtr(object),0,0x40);
        Voice voice;voice.obj=object;voice.default_device=device;
        voice.tag=1;voice.channels=1;voice.rate=48000;voice.bits=16;voice.align=2;
        voice.data=SYM(DSound_DefaultSilentData);voice.bytes=voice.play_len=voice.loop_len=64;
        voice.playing=true;voice.looping=true;
        if(!g_voices.emplace(object,std::move(voice)).second)
            throw std::logic_error("Native older audio buffer identity reused");
    }catch(const std::bad_alloc&){mem::FreeSystem(object);return 0x8007000eu;}
    catch(...){mem::FreeSystem(object);throw;}
    // The source's initial looping silent buffer retains the device too.
    // Retain through that exact CPU helper;the original public Release owns
    // the conditional final-buffer release and the original pool destructor.
    const auto refs=kernel::CallGuest(ctx,SYM(TEMP_DSoundDeviceRetain),&device,1);
    if(refs!=2)throw std::logic_error("Older original audio retain contract changed");
#if TEMP_RECOMP_AUDIO_GP
    W32(device + 8, listener->settings.address);
    W32(device + 12, listener->listener.address);
    g_gp_listener = std::move(listener);
#endif
    W32(device+24,object);g_ds=device+8;
    LOGI("dsound: older native device initialized; original 64-byte silent loop");
    return 0;
}

X86_EXTERN_FUNC(GUEST_ORIG(IDirectSoundBuffer_Release));
HLE_STDCALL(IDirectSoundBuffer_Release, 1) {
    std::unique_lock<std::recursive_mutex>lock(g_lock);
    const auto object=a[0];auto*voice=Find(object);
    if(!voice||voice->stream)throw std::invalid_argument("Unknown older native audio buffer");
    if(voice->original_buffer){
        // The original software refcount serializes last destruction. Its
        // deleting destructor releases native state at that exact boundary.
        lock.unlock();const auto stack=ctx.esp;
        GUEST_ORIG(IDirectSoundBuffer_Release)(ctx,kernel::g_base);
        if(ctx.esp!=stack+8)throw std::logic_error("Older buffer release stack changed");
        const auto result=ctx.eax;ctx.esp=stack;return result;
    }
    if(!voice->default_device)return ReleaseBufferVoice(object);
    const auto device=voice->default_device;
    if(voice->refs<=0)throw std::logic_error("Invalid older native silent-buffer reference count");
    if(--voice->refs>0)return uint32_t(voice->refs);
#if TEMP_RECOMP_AUDIO_GP
    if (g_gp_listener) {
        if (R32(device + 4) != 1 || R32(device + 8) != g_gp_listener->settings.address ||
            R32(device + 12) != g_gp_listener->listener.address)
            throw std::logic_error("Original 3925 listener does not belong to the final device release");
        W32(device + 8, 0);
        W32(device + 12, 0);
        g_gp_session.reset();
        g_gp_listener.reset();
        g_gp_progress.notify_all();
    }
#endif
    g_voices.erase(object);mem::FreeSystem(object);
    // Original software destruction may acquire the library's own lock.
    // Never acquire it while holding the independent native mixer lock.
    lock.unlock();kernel::CallGuest(ctx,SYM(TEMP_DSoundDeviceDrop),&device,1);lock.lock();
    if(!R32(SYM(DSound_DeviceSingleton))&&g_ds==device+8) {
#if TEMP_RECOMP_AUDIO_GP
        g_gp_session.reset();
#endif
        g_ds=0;
    }
    return 0;
}
#endif
