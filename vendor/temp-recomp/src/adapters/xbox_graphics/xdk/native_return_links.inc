// Source command return links, with a bounded native view for routing only.
// Guest words stay unchanged until actual native GPU completion. All external
// memory dependencies and opaque operations drain before consuming these words.
// Optional visibility entries share this source-publication order;GPU tokens
// and results remain native. No entry publishes before actual completion.
// Implemented in owned_return_source.inc;no guest context/callback is retained.
bool NativeOwnedReturnsEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_OWNED_RETURN_PUBLICATION");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_OWNED_RETURN_PUBLICATION must be0or1");}();return enabled;
}
bool OwnedNativeReturnPending();
bool OwnedNativeReturnHasRetainedSpans();
bool OwnedNativeReturnOverlaps(uint32_t,uint64_t,bool reports_only=false);
uint32_t ReadOwnedNativeReturnWord(uint32_t);
void ReadOwnedNativeReturnData(uint32_t,uint64_t,bool reports_only=false);
void ServiceOwnedNativeReturns();
void DrainOwnedNativeReturns();
void ReleaseOwnedNativeReturns();
void EndOwnedNativeReturnQuery(uint32_t);
struct NativeReturnDependency {};
inline bool ParseBatchedVisibilityCompletion(const char*value){
    if(!value||!std::strcmp(value,"0"))return false;
    if(!std::strcmp(value,"1"))return true;
    throw std::invalid_argument("TEMP_RECOMP_BATCHED_VISIBILITY_COMPLETION must be0or1");
}
inline bool BatchedVisibilityCompletion(){
    static const bool enabled=ParseBatchedVisibilityCompletion(std::getenv("TEMP_RECOMP_BATCHED_VISIBILITY_COMPLETION"));return enabled;
}
inline bool VisibilityCloseBeforeDrain(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_VISIBILITY_CLOSE_BEFORE_DRAIN");
        if(!v||!std::strcmp(v,"0"))return false;
        if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_VISIBILITY_CLOSE_BEFORE_DRAIN must be0or1");}();
    return enabled;
}
gpu::Backend* NativeReturnBackend(){return g_backend?std::addressof(*g_backend):nullptr;}

inline size_t NativeReturnCapacity();
inline bool NativeReturnBoundsEnabled();
void CompleteNativeReturnQuery(gpu::Backend&,gpu::VisibilityReport);

struct NativeReturnHost {
    using Backend = gpu::Backend;
    using MappingToken = mem::BackingMapToken;
    using BackingLease = mem::BackingLease;

    static Backend* CurrentBackend() { return NativeReturnBackend(); }
    static size_t Capacity() { return NativeReturnCapacity(); }
    static bool BoundsEnabled() { return NativeReturnBoundsEnabled(); }
    static uint32_t PhysicalAddress(uint32_t address) { return mem::PhysicalFromVirtualInline(address); }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static void WriteWord(uint32_t address,uint32_t value) { W32(address,value); }
    static uint32_t ReadEarlierWord(uint32_t address) { return ReadOwnedNativeReturnWord(address); }
    static void DrainEarlier() { DrainOwnedNativeReturns(); }
    static void CompleteQuery(Backend& backend,gpu::VisibilityReport report) {
        CompleteNativeReturnQuery(backend,report);
    }
};

using NativeReturnLinks = xdk::ScopedReturnJournal<NativeReturnHost>;
using NativeExternalConstantSpan = NativeReturnLinks::ConstantSpan;
using NativeReturnCopy = NativeReturnLinks::NativeReturnCopy;
using NativeReturnWrite = NativeReturnLinks::NativeReturnWrite;
inline size_t ParseNativeReturnCapacity(const char* value){
    if(!value)return 64;
    if(!std::strcmp(value,"16"))return 16;
    if(!std::strcmp(value,"64"))return 64;
    throw std::invalid_argument("TEMP_RECOMP_NATIVE_RETURN_CAPACITY must be16or64");
}
inline size_t NativeReturnCapacity(){
    static const size_t capacity=[] {
        const char* value=std::getenv("TEMP_RECOMP_NATIVE_RETURN_CAPACITY");
        const auto limit=ParseNativeReturnCapacity(value);
        if(diag::Perf())LOGR("native return journal ready: capacity %zu entry %zu storage %zu selector %s",limit,sizeof(NativeReturnWrite),sizeof(NativeReturnWrite)*64,value?value:"default");
        return limit;
    }();
    return capacity;
}
// Serialized by the existing device/source lock. Keep allocator and upload
// storage reclamation prompt while real closed-query checkpoints replace
// redundant whole-device drains. No guest job/context survives a source scope.
void CompleteNativeReturnQuery(gpu::Backend&backend,gpu::VisibilityReport report){
    if(!gpu::NativeVisibilityDeliveryEnabled()||!report.value)throw std::logic_error("Native return query checkpoint unavailable");
    // Real query completion AND the same prompt allocator/upload reclamation.
    // Queued backends may overlap their requests;neither acknowledgement is skipped.
    backend.CompleteVisibilityReport(report);
    if(diag::Perf()){
        static const bool announced=[] {LOGR("native query checkpoint return publication enabled:prompt");return true;}();
        (void)announced;
    }
}
inline bool ParseNativeReturnBounds(const char*value){
    if(!value||!std::strcmp(value,"0"))return false;
    if(!std::strcmp(value,"1"))return true;
    throw std::invalid_argument("TEMP_RECOMP_NATIVE_RETURN_BOUNDS must be0or1");
}
inline bool NativeReturnBoundsEnabled(){
    static const bool enabled=[] {
        const bool enabled=ParseNativeReturnBounds(std::getenv("TEMP_RECOMP_NATIVE_RETURN_BOUNDS"));
        if(enabled)LOGR("native return address bounds enabled:32-byte conservative summary");
        return enabled;
    }();return enabled;
}
thread_local NativeReturnLinks*g_native_return_links=nullptr;
void DrainNativeReturns(const char* reason="opaque boundary"){
    TEMP_XBE_ZONE("Native source return boundary");
    TEMP_XBE_ZONE_TEXT(reason,std::strlen(reason));
    DrainOwnedNativeReturns();if(g_native_return_links)g_native_return_links->Drain(reason);
}
void DrainLocalNativeReturns(const char*reason){if(g_native_return_links&&g_native_return_links->Pending())DrainNativeReturns(reason);}
void ReadNativeReturnData(uint32_t at,uint64_t bytes){
    if(g_native_return_links&&g_native_return_links->Overlaps(at,bytes))DrainNativeReturns("source data dependency");
    else ReadOwnedNativeReturnData(at,bytes);
}
void ReadNativeReportData(uint32_t at,uint64_t bytes){
    if(g_native_return_links&&g_native_return_links->ReportOverlaps(at,bytes))DrainNativeReturns("source report dependency");
    else ReadOwnedNativeReturnData(at,bytes,true);
}
void RequireNativeReturnData(uint32_t at,uint64_t bytes){
    if((g_native_return_links&&g_native_return_links->Overlaps(at,bytes))||OwnedNativeReturnOverlaps(at,bytes))throw NativeReturnDependency{};
}
uint32_t NativeReturnWord(uint32_t at){return g_native_return_links?g_native_return_links->Read(at):ReadOwnedNativeReturnWord(at);}
void RequireNativeReturnHost(const void*ptr,uint64_t bytes){
    if(!bytes||(!(g_native_return_links&&g_native_return_links->Pending())&&!OwnedNativeReturnPending()))return;
    const auto base=reinterpret_cast<uintptr_t>(HostPtr(0)),address=reinterpret_cast<uintptr_t>(ptr);
    if(address>=base&&uint64_t(address-base)<=UINT32_MAX)RequireNativeReturnData(uint32_t(address-base),bytes);
}
// Retained earlier-scope returns need the same header/data contract as the
// local journal. Capture immutable native descriptions before queued drawing;
// alias guards throw to the caller,which releases its lease before waiting.
template<class Capture>void CaptureNativeReturnDrawSurfaces(gpu::State&state,Capture&&capture){
    if(!(g_native_return_links&&g_native_return_links->Pending())&&!OwnedNativeReturnPending())return;
    for(auto*surface:{&state.rt,&state.zs})if(surface->header){
        RequireNativeReturnData(surface->header,20);
        gpu::Surface captured;
        if(!capture(*surface,captured))throw std::invalid_argument("Native return draw surface capture failed");
        *surface=std::move(captured);
    }
}
void CheckNativeReturnDraw(const gpu::State&s){
    if(!(g_native_return_links&&g_native_return_links->Pending())&&!OwnedNativeReturnPending())return;
    // Header-based or uncaptured resources require the ordinary completion
    // boundary. Explicit inline targets/images have concrete borrowed spans.
    for(const auto*surface:{&s.rt,&s.zs}){
        if(surface->header)throw NativeReturnDependency{};
        RequireNativeReturnHost(surface->storage.image.bytes.data(),surface->storage.image.bytes.size());
        RequireNativeReturnHost(surface->storage.mirror_data,surface->storage.mirror_bytes);
    }
    for(unsigned i=0;i<4;++i){
        if(s.textures[i]||s.palettes[i])throw NativeReturnDependency{};
        RequireNativeReturnHost(s.images[i].bytes.data(),s.images[i].bytes.size());
        RequireNativeReturnHost(s.palette_views[i].colours,uint64_t(s.palette_views[i].count)*4);
    }
}
enum class NativeReturnMode {Disabled,Automatic,Required};
NativeReturnMode NativeReturnPolicy(){
    static const auto mode=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_RETURN_LINKS");
        if(!v||!std::strcmp(v,"auto"))return NativeReturnMode::Automatic;
        if(!std::strcmp(v,"0"))return NativeReturnMode::Disabled;
        if(!std::strcmp(v,"1"))return NativeReturnMode::Required;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_RETURN_LINKS must be auto,0 or1");}();
    return mode;
}
struct NativeReturnScope {
    NativeReturnLinks links;
private:
    NativeReturnLinks*previous_=nullptr,*installed_=nullptr;
    bool entered_=false;
public:
    NativeReturnScope(){
        const auto policy=NativeReturnPolicy();
        if(policy==NativeReturnMode::Disabled){
            if(NativeOwnedReturnsEnabled())throw std::logic_error("Owned publication requires native return routing");
            return;
        }
        const bool supported=g_backend&&g_backend->SupportsRecordedGeometry();
        if(!supported&&policy==NativeReturnMode::Required)
            throw std::logic_error("Native return links require a recorded-geometry backend");
        // Publish the parent's words through real GPU completion before entering
        // another context. The child never borrows its parent's routing journal.
        previous_=g_native_return_links;
        if(NativeOwnedReturnsEnabled()&&(!supported||!g_backend->SupportsOwnedVisibilityResults()||BatchedVisibilityCompletion()))
            throw std::logic_error("Owned publication requires native delivery/geometry without capture or batched completion");
        if(previous_){DrainOwnedNativeReturns();previous_->Drain("nested context");}
        ServiceOwnedNativeReturns();
        installed_=supported?&links:nullptr;
        entered_=true;g_native_return_links=installed_;
    }
    NativeReturnScope(const NativeReturnScope&)=delete;
    NativeReturnScope&operator=(const NativeReturnScope&)=delete;
    ~NativeReturnScope(){if(entered_&&g_native_return_links==installed_)g_native_return_links=previous_;}
    void Finish(){if(links.Pending())links.Drain("scope finish");else ServiceOwnedNativeReturns();}
};
