// Shared command-producer adapter. GPU retirement only supplies immutable
// metadata;all real game-word writes run on this existing graphics/source caller.
namespace {
struct OwnedNativeReturnContext {
    gpu::Backend*backend=NativeReturnBackend();
    std::shared_ptr<xdk::OwnedReturnPublications>publications=xdk::OwnedReturnPublications::Create();
    xdk::OwnedReturnRouting routing{*publications};
    void Check()const{
        if(!backend||NativeReturnBackend()!=backend||!backend->SupportsOwnedVisibilityResults())
            throw std::logic_error("Owned return backend/context/capture changed");
    }
};
std::unique_ptr<OwnedNativeReturnContext>g_owned_native_returns;
// Release is called under the graphics lock,outside BackingLease. It must
// cancel/join publication even when an earlier walk/drain fails. No guest
// callback or native GPU completion is fabricated during this cleanup.
struct OwnedNativeReturnRelease {
    ~OwnedNativeReturnRelease(){
        auto context=std::move(g_owned_native_returns);
        if(context)context->publications->Close();
    }
};

OwnedNativeReturnContext&OwnedReturnContext(){
    if(!NativeOwnedReturnsEnabled()||!g_backend||!g_backend->SupportsOwnedVisibilityResults())
        throw std::logic_error("Owned source publication unavailable");
    if(!g_owned_native_returns)g_owned_native_returns=std::make_unique<OwnedNativeReturnContext>();
    g_owned_native_returns->Check();return *g_owned_native_returns;
}
bool OwnedNativeReturnHasRetainedSpans() {
    return g_owned_native_returns && g_owned_native_returns->routing.RetainedSpans();
}
bool OwnedNativeReturnPending(){
    return g_owned_native_returns&&g_owned_native_returns->routing.Pending();
}
bool OwnedNativeReturnOverlaps(uint32_t at,uint64_t bytes,bool reports_only){
    if(!g_owned_native_returns||!g_owned_native_returns->routing.RetainedSpans())return false;
    auto&ctx=*g_owned_native_returns;ctx.Check();
    return reports_only?ctx.routing.ReportOverlaps(at,bytes):ctx.routing.Overlaps(at,bytes);
}
uint32_t ReadOwnedNativeReturnWord(uint32_t at){
    if(!g_owned_native_returns||!g_owned_native_returns->routing.RetainedSpans())return R32(at);
    auto&ctx=*g_owned_native_returns;ctx.Check();return ctx.routing.ReadWord(at,[](uint32_t address){return R32(address);});
}
void ServiceOwnedNativeReturns(){
    if(!g_owned_native_returns)return;
    auto&ctx=*g_owned_native_returns;ctx.Check();
    ctx.publications->PublishReady();ctx.routing.PurgeReady();
}
void ReadOwnedNativeReturnData(uint32_t at,uint64_t bytes,bool reports_only){
    if(!g_owned_native_returns||!g_owned_native_returns->routing.RetainedSpans())return;
    auto&ctx=*g_owned_native_returns;ctx.Check();
    if(const auto prefix=ctx.routing.RequiredPrefix(at,bytes,reports_only)){
        TEMP_XBE_ZONE("Native owned return data dependency");TEMP_XBE_ZONE_ID(prefix);
        ctx.publications->WaitThrough(prefix);ctx.routing.PurgeReady();
    }
}
void DrainOwnedNativeReturns(){
    if(!g_owned_native_returns)return;
    auto&ctx=*g_owned_native_returns;ctx.Check();
    const auto prefix=ctx.publications->Snapshot();
    if(prefix.progress){TEMP_XBE_ZONE("Native owned return opaque dependency");ctx.publications->WaitThrough(prefix.prefix);}
    ctx.routing.PurgeReady();
}
void ReleaseOwnedNativeReturns(){
    if(!g_owned_native_returns)return;
    OwnedNativeReturnRelease release;
    DrainOwnedNativeReturns();
}
void EndOwnedNativeReturnQuery(uint32_t target){
    TEMP_XBE_ZONE("Native owned query source transfer");TEMP_XBE_ZONE_ID(target);
    auto&ctx=OwnedReturnContext();
    if(!g_native_return_links)throw std::logic_error("Owned query transfer without source scope");
    // Stage only after any original-ready/reuse bookkeeping window is joined.
    g_visibility_reports.PrepareOwnedEnd(target,*g_backend,PublishNativeVisibilityReport);
    if(const auto prefix=ctx.routing.ReportAdmissionPrefix(target)){
        ctx.publications->WaitThrough(prefix);ctx.routing.PurgeReady();
    }
    std::array<xdk::OwnedReturnPublications::Copy,64>copies;
    size_t count=0;
    g_native_return_links->ForEachCopy([&](const NativeReturnCopy& copy){
        copies[count++]={copy.source,copy.destination,copy.value,copy.prior,copy.mapping};
    });
    const auto source=std::span<const xdk::OwnedReturnPublications::Copy>{copies.data(),count};
    if(ctx.publications->Pending()==xdk::OwnedReturnPublications::Capacity)DrainOwnedNativeReturns();
    xdk::OwnedReturnPublications::Ticket ticket;
    try{ticket=ctx.publications->Stage(source,target);}
    catch(const std::length_error&){
        // Actual bounded ownership pressure:reclaim the earlier prefix,then
        // retry the same owned operation. No compatibility completion is faked.
        DrainOwnedNativeReturns();ticket=ctx.publications->Stage(source,target);
    }
    try{
        ctx.routing.Append(ticket.routing);
        g_visibility_reports.EndOwned(target,*g_backend,ticket.result,ticket.publication,PublishNativeVisibilityReport);
        g_native_return_links->RelinquishOwnedCopies();
    }catch(...){ticket.result->Fail(std::current_exception());throw;}
    if(diag::Perf()){
        static const bool announced=[] {LOGR("native owned return publication:source-thread writes,immutable cross-scope routing,actual native query results,bounded GPU epochs");return true;}();
        (void)announced;
    }
}
} // namespace
