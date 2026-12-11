// Included inside d3d's private namespace. All addresses come from the device
// recognized for this image; no original game counters/functions are patched.
#if XDK_VertexShader_RecordVersion == 3925
std::atomic<std::shared_ptr<xdk::SourcePresentation3925>>g_source_presentation3925;
temp_recomp::NativeHostWorker g_source_presentation_worker3925;
thread_local bool on_source_presentation3925=false;
struct PresentationMemory3925 {
    uint32_t device;
    uint32_t Read(uint32_t at){return R32(device+at);}
    void Write(uint32_t at,uint32_t value){W32(device+at,value);}
    void Copy(uint32_t at,std::span<uint8_t>out){std::memcpy(out.data(),HostPtr(device+at),out.size());}
};
template<class Work>decltype(auto) AccessPresentation3925(uint32_t device,Work work){
    mem::BackingLease lease;
    if(!lease.Contains(device,xdk::PresentationLayout3925::device_bytes)||
       !lease.Contains(kDevicePtr,4)||R32(kDevicePtr)!=device)
        throw std::invalid_argument("Older presentation device identity/backing changed");
    PresentationMemory3925 memory{device};return work(memory);
}
void StopSourcePresentation3925(){
    auto state=g_source_presentation3925.load(std::memory_order_acquire);
    if(!state)return;
    state->Close();
    if(on_source_presentation3925)return;
    if (!g_source_presentation_worker3925.JoinFor(std::chrono::seconds(2)))
        throw std::runtime_error("Older source presentation worker did not stop");
    g_source_presentation3925.store({},std::memory_order_release);
}
void ReleaseSourcePresentation3925(){
    if(!g_source_presentation3925.load(std::memory_order_acquire))return;
    // Device replacement is an actual idle boundary,not a per-frame flush.
    if(g_backend)g_backend->Flush();
    StopSourcePresentation3925();
}
void PulseSourcePresentation3925(bool field){
    if(auto state=g_source_presentation3925.load(std::memory_order_acquire))state->Pulse(field);
}
void InitializeSourcePresentation3925(){
    XDK_REQUIRE("older presentation protocol",XDK_DATA(D3DDevice_Present),XDK_DATA(TEMP_D3DSoftwareMethod));
    if(!g_backend||!g_backend->SupportsSourcePresentation())
        throw std::logic_error("Older source presentation requires a native display completion owner");
    if(g_source_presentation3925.load(std::memory_order_acquire))throw std::logic_error("Older source presentation initialized twice");
    auto state=std::make_shared<xdk::SourcePresentation3925>();
    auto*backend=g_backend.get();const uint32_t device=kDevice;
    // The presentation plan and delivery use host state and validated
    // guest mappings. This worker never executes code on a guest context.
    g_source_presentation_worker3925.Start([state,backend,device](std::stop_token stop){
        kernel::NameHostThread("source presentation");
        const std::stop_callback cancel(stop, [state] { state->Close(); });
        on_source_presentation3925=true;
        try{state->Run([&](xdk::SourceFlip3925 flip,temp_recomp::CompletionMarker marker,xdk::SourcePresentation3925&owner){
            xdk::DeliverSourcePresentation3925(flip, std::move(marker), owner,
                [device](auto&& work) { return AccessPresentation3925(device, work); },
                [backend](uint32_t physical, const temp_recomp::CompletionMarker& completion,
                          std::span<const uint8_t> gamma) {
                    callback_service::DeliveryScope scope(*backend, completion, gamma, true);
                    d3d::PresentFramebufferOffset(physical);
                });
            // The displayed count was committed above; wake a throttled Present.
            kernel::NotifyPresentedFrame();

        });}
        catch(const xdk::SourcePresentation3925::Canceled&){
            if(!kernel::ShutdownRequested()){LOGE("Unexpected older presentation cancellation");kernel::Shutdown(1);}
        }
        catch(const kernel::ShutdownCancellation&){if(!kernel::ShutdownRequested())kernel::Shutdown(1);}
        catch(const std::exception&error){LOGE("Older source presentation failed: %s",error.what());kernel::Shutdown(1);}
        on_source_presentation3925=false;
    });
    g_source_presentation3925.store(std::move(state),std::memory_order_release);
}
struct SourcePresentationHost3925 {
    static void ReadPacket(uint32_t at, std::span<uint32_t> words) {
        mem::BackingLease lease;
        if (!lease.Contains(at, static_cast<uint32_t>(words.size_bytes())))
            throw std::invalid_argument("Unmapped older source presentation packet");
        std::memcpy(words.data(), HostPtr(at), words.size_bytes());
    }
    static bool HasBackend() { return bool(g_backend); }
    static auto CurrentOwner() { return g_source_presentation3925.load(std::memory_order_acquire); }
    static void RequireFramebuffer(uint32_t physical) {
        const auto mode = g_framebuffer_mode.Read();
        mem::BackingLease lease;
        xdk::DescribeFramebuffer(physical, mode.width, mode.height, mode.format, mem::kPhysicalSize, mem::kKernelDataSize,
            [&](uint32_t offset, uint32_t bytes) { return lease.Contains(mem::VirtualFromPhysical(offset), bytes); });
    }
    static void SyncDeferredState() { SyncDeferred(); }
    static void QueueBoundary(temp_recomp::CompletionMarker marker) {
        g_backend->QueueSourcePresentationBoundary(std::move(marker));
    }
};

uint32_t TrySourcePresentation3925(uint32_t at, uint32_t end, bool draw_ready) {
    SourcePresentationHost3925 host;
    return xdk::AdmitSourcePresentation3925(at, end, draw_ready, host);
}

#endif
