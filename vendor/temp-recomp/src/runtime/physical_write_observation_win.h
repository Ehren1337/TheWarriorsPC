#pragma once
#ifdef _WIN32
#include "host_write_exclusion.h"
#include "mapped_write_epochs_win.h"
#include "core/host_memory_writes.h"
#include "core/log.h"
#include <optional>
#include "../render/snapshot_capture_scope.h"
namespace temp_recomp {
// Native runtime integration. Explicit observation audits every comparison;
// reuse omits only a matching immutable source proof. Registration/authority
// and all untracked/dirty-source checks remain.
class PhysicalWriteObservation final:public HostWriteService {
    std::array<uintptr_t,2>aliases_;
    size_t bytes_;
    const bool reuse_;
    const bool interior_compare_=reuse_&&InteriorCompareEnabled();
    struct InteriorStats {
        std::atomic<uint64_t> attempts{0}, matches{0}, differences{0}, compared{0}, skipped{0}, certificates{0};
    } interior_stats_;
    static bool InteriorCompareEnabled() {
        const char* value=std::getenv("TEMP_RECOMP_PHYSICAL_INTERIOR_COMPARE");
        if(!value||!std::strcmp(value,"1"))return true;
        if(!std::strcmp(value,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_PHYSICAL_INTERIOR_COMPARE must be 0 or 1");
    }
    const bool reporting_=std::getenv("TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION")||std::getenv("TEMP_RECOMP_PHYSICAL_WRITE_REUSE")||(std::getenv("XBE_PERF")&&!std::strcmp(std::getenv("XBE_PERF"),"1"));
    MappedWriteEpochs pages_;
    std::atomic<uint64_t>comparisons_{0},compared_bytes_{0},predicted_{0},predicted_bytes_{0},deferred_{0},untracked_{0},misses_{0};
    std::atomic<uint64_t>skipped_{0},skipped_bytes_{0},full_checks_{0},full_check_bytes_{0};
    HostWriteExclusion* const private_writes_;
    HostWriteBinding binding_;
    std::optional<HostWriteExclusion::Binding> native_stores_;
    struct ReadProof final:ByteObservation {
        MappedWriteEpochs&pages;MappedWriteEpochs::Ticket ticket;
        ReadProof(uint64_t identity,const void*expected,size_t bytes,MappedWriteEpochs&p,MappedWriteEpochs::Ticket&&t):ByteObservation(identity,expected,bytes),pages(p),ticket(std::move(t)){}
        bool Unchanged(const void*data,size_t bytes)const noexcept override{return pages.Unchanged(ticket,data,bytes);}
    };
    struct SourceProof final:SourceVersionProof {
        MappedWriteEpochs&pages;MappedWriteEpochs::Ticket ticket;
        SourceProof(uint64_t identity,size_t bytes,MappedWriteEpochs&p,const MappedWriteEpochs::Ticket&t):SourceVersionProof(identity,bytes),pages(p),ticket(t){}
        SourceProof(uint64_t identity,size_t bytes,MappedWriteEpochs&p,MappedWriteEpochs::Ticket&&t):SourceVersionProof(identity,bytes),pages(p),ticket(std::move(t)){}
        bool CheckUnchanged(const void*data,size_t bytes)const noexcept override{return pages.Unchanged(ticket,data,bytes);}
        size_t MetadataBytes()const noexcept override{return sizeof(*this)+ticket.versions.capacity()*sizeof(uint64_t);}
    };
    struct PoolProof final : SnapshotInteriorProof {
        const uint8_t* const expected;
        const MappedWriteEpochs::Ticket ticket;
        PoolProof(const uint8_t* data, MappedWriteEpochs::Ticket&& captured)
            : expected(data), ticket(std::move(captured)) {}
        size_t BudgetBytes() const noexcept override {
            return sizeof(*this) + ticket.versions.capacity() * sizeof(uint64_t);
        }
    };

    static bool CapturePooledSnapshot(const void* context, const uint8_t* current, size_t bytes,
                                     const uint8_t* expected, SnapshotCaptureScope::Proof& proof,
                                     SnapshotCaptureScope::Copy copy, void* target) {
        const auto& service=*static_cast<const PhysicalWriteObservation*>(context);
        if(const auto* prior=dynamic_cast<const PoolProof*>(proof.get()); prior&&expected&&prior->expected==expected){
            const auto match=service.pages_.CompareGuardedEdges(prior->ticket,current,bytes,[&](size_t offset,size_t n){
                return !std::memcmp(current+offset,expected+offset,n);
            });
            if(match==MappedWriteEpochs::EdgeComparison::Match)return true;
        }
        proof.reset();
        MappedWriteEpochs::Ticket ticket;
        try {
            ticket=service.pages_.SampleArmedInterior(current,bytes);
        } catch (const std::bad_alloc&) {
            // Snapshot ownership does not depend on allocating proof metadata.
        }
        const auto* stored=copy(target);
        if(service.pages_.InteriorUnchanged(ticket,current,bytes)) {
            try {
                proof=std::make_unique<const PoolProof>(stored,std::move(ticket));
            } catch (const std::bad_alloc&) {
                // The ordinary immutable snapshot is already complete.
            }
        }
        return false;
    }

    struct Writes {
        HostWriteExclusion::WriteLease private_span;
        std::array<MappedWriteEpochs::ExternalWriteLease,2> aliases;
    };
    bool Contains(const void*data,size_t bytes)const noexcept{
        if(!bytes||bytes>bytes_)return false;const auto address=reinterpret_cast<uintptr_t>(data);
        for(auto base:aliases_)if(address>=base&&address-base<=bytes_-bytes)return true;return false;
    }
    bool FullCompare(const void*expected,const void*current,size_t bytes){
        full_checks_.fetch_add(1,std::memory_order_relaxed);
        full_check_bytes_.fetch_add(bytes,std::memory_order_relaxed);
        return !std::memcmp(expected,current,bytes);
    }
    void Report(uint64_t count)const{
        if(!reporting_||(count!=1&&(count&16383)))return;const auto s=Stats();
        LOGR("physical byte observation: comparisons %llu bytes %llu predicted %llu predicted_bytes %llu deferred %llu untracked %llu misses %llu faults %llu metadata %llu skipped %llu skipped_bytes %llu full_checks %llu full_check_bytes %llu mode %s",
            static_cast<unsigned long long>(s.comparisons),static_cast<unsigned long long>(s.compared_bytes),static_cast<unsigned long long>(s.predicted),static_cast<unsigned long long>(s.predicted_bytes),
            static_cast<unsigned long long>(s.deferred),static_cast<unsigned long long>(s.untracked),static_cast<unsigned long long>(s.misses),static_cast<unsigned long long>(s.faults),static_cast<unsigned long long>(s.metadata_bytes),
            static_cast<unsigned long long>(s.skipped),static_cast<unsigned long long>(s.skipped_bytes),static_cast<unsigned long long>(s.full_checks),static_cast<unsigned long long>(s.full_check_bytes),reuse_?"reuse":"observe");
        if(interior_compare_)LOGR("physical interior compare: comparisons %llu attempts %llu matches %llu differences %llu edge_bytes %llu skipped_bytes %llu certificates %llu",
            static_cast<unsigned long long>(count),static_cast<unsigned long long>(interior_stats_.attempts.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(interior_stats_.matches.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(interior_stats_.differences.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(interior_stats_.compared.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(interior_stats_.skipped.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(interior_stats_.certificates.load(std::memory_order_relaxed)));
    }
public:
    PhysicalWriteObservation(void*first,void*second,size_t bytes,bool reuse=false,
                             HostWriteExclusion* private_writes=nullptr):
        aliases_{reinterpret_cast<uintptr_t>(first),reinterpret_cast<uintptr_t>(second)},bytes_(bytes),
        reuse_(reuse),pages_(first,second,bytes),private_writes_(private_writes),binding_(*this){
        if(private_writes_)native_stores_.emplace(*private_writes_);
        LOGR("physical write tracking ready: mode %s bytes %llu metadata %llu",reuse_?"reuse":"observe",static_cast<unsigned long long>(bytes_),static_cast<unsigned long long>(pages_.MetadataBytes()));
    }
    bool HasGuestProtection() const noexcept { return pages_.HasGuestProtection(); }
    DWORD GuestProtection(const void* address) noexcept { return pages_.GuestProtection(address); }
    MappedWriteEpochs::GuestChange SetGuestProtection(void* address, size_t bytes, DWORD protection,
                                                      bool guest_excluded = false) {
        return pages_.SetGuestProtection(address, bytes, protection, guest_excluded);
    }
    HostWriteLease Begin(void*destination,size_t bytes)override{
        const auto address=reinterpret_cast<uintptr_t>(destination);
        if(!bytes||address>UINTPTR_MAX-bytes)return{};
        auto private_span=private_writes_?private_writes_->Begin(destination,bytes):HostWriteExclusion::WriteLease{};
        const auto end=address+bytes;
        const auto admit_alias=[&](uintptr_t base){
            const auto begin=std::max(address,base),stop=std::min(end,base+bytes_);
            if(begin>=stop)return MappedWriteEpochs::ExternalWriteLease{};
            return pages_.AdmitExternalWrite(reinterpret_cast<void*>(begin),stop-begin);
        };
        Writes writes{std::move(private_span),{admit_alias(aliases_[0]),admit_alias(aliases_[1])}};
        return writes.private_span||writes.aliases[0]||writes.aliases[1]
                   ?HostWriteLease::Own(std::move(writes)):HostWriteLease{};
    }
    bool TryPublishCaptured(const HostWriteExclusion::CaptureLease& capture, void* destination,
                            size_t bytes, void (*publish)(void*) noexcept, void* context) noexcept {
        return private_writes_ && capture.Covers(*private_writes_, destination, bytes) &&
               pages_.TryPublishWritable(destination, bytes, publish, context);
    }
    bool TryPublishCaptured(const HostWriteExclusion::CaptureLease& capture, void* allocation_span,
                            size_t bytes, std::span<const MappedWriteEpochs::WriteRange> destinations,
                            void (*publish)(void*) noexcept, void* context) noexcept {
        return private_writes_ && capture.Covers(*private_writes_, allocation_span, bytes) &&
               pages_.TryPublishWritable(destinations, publish, context);
    }
    bool Compare(const void*expected,const void*current,size_t bytes,std::shared_ptr<const ByteObservation>&observation)override{
        const auto count=comparisons_.fetch_add(1,std::memory_order_relaxed)+1;compared_bytes_.fetch_add(bytes,std::memory_order_relaxed);
        if(!Contains(current,bytes)){untracked_.fetch_add(1,std::memory_order_relaxed);observation.reset();const bool matched=FullCompare(expected,current,bytes);Report(count);return matched;}
        bool matched=false;
        const bool bound=observation&&observation->source_identity==Identity()&&
            observation->expected_data==expected&&observation->expected_bytes==bytes;
        const bool predicted=bound&&observation->Unchanged(current,bytes);
        if(predicted){
            if(reuse_){
                // The proof is linearized at the successful epoch check above.
                // Later CPU/host writes invalidate the next call;queued draws
                // retain the old immutable image and its ordinary authority checks.
                predicted_.fetch_add(1,std::memory_order_relaxed);predicted_bytes_.fetch_add(bytes,std::memory_order_relaxed);
                skipped_.fetch_add(1,std::memory_order_relaxed);skipped_bytes_.fetch_add(bytes,std::memory_order_relaxed);
                Report(count);return true;
            }
            matched=FullCompare(expected,current,bytes);
            const bool still_coherent=observation->Unchanged(current,bytes);
            if(still_coherent&&!matched){misses_.fetch_add(1,std::memory_order_relaxed);observation.reset();throw std::runtime_error("Physical byte observation missed a source write");}
            if(still_coherent&&matched){predicted_.fetch_add(1,std::memory_order_relaxed);predicted_bytes_.fetch_add(bytes,std::memory_order_relaxed);}
            else observation.reset();
        }else{
            // Keep normal admission/aging even when an existing certificate
            // can replace most of the payload read. Audit and small spans
            // use the ordinary exact byte comparison.
            // The supported case is a large span sharing a page with
            // neighboring data. Preserve ordinary reads for whole pages.
            const bool try_interior=interior_compare_&&bytes>=32*1024&&pages_.HasUnalignedBoundary(current,bytes);
            const auto* prior=try_interior&&bound?dynamic_cast<const ReadProof*>(observation.get()):nullptr;
            bool deferred_compare=false, matched_prior=false;
            MappedWriteEpochs::Ticket interior;
            auto ticket=pages_.ObserveStable(current,bytes,[&]{
                if(prior&&deferred_compare){
                    size_t checked=0;
                    const auto result=pages_.CompareGuardedEdges(prior->ticket,current,bytes,[&](size_t offset,size_t length){
                        checked+=length;
                        return !std::memcmp(static_cast<const uint8_t*>(expected)+offset,
                                            static_cast<const uint8_t*>(current)+offset,length);
                    });
                    using Edge=MappedWriteEpochs::EdgeComparison;
                    interior_stats_.attempts.fetch_add(1,std::memory_order_relaxed);
                    interior_stats_.compared.fetch_add(checked,std::memory_order_relaxed);
                    if(result!=Edge::Refused){
                        matched=matched_prior=result==Edge::Match;
                        (matched?interior_stats_.matches:interior_stats_.differences).fetch_add(1,std::memory_order_relaxed);
                        if(matched)interior_stats_.skipped.fetch_add(bytes-checked,std::memory_order_relaxed);
                        return;
                    }
                }
                if(deferred_compare)interior=pages_.SampleArmedInterior(current,bytes);
                matched=FullCompare(expected,current,bytes);
            },try_interior?&deferred_compare:nullptr);
            if(matched&&ticket.coherent)
                observation=std::make_shared<const ReadProof>(Identity(),expected,bytes,pages_,std::move(ticket));
            else if(!matched_prior){
                if(!ticket.coherent)deferred_.fetch_add(1,std::memory_order_relaxed);
                if(matched&&pages_.InteriorUnchanged(interior,current,bytes)){
                    observation=std::make_shared<const ReadProof>(Identity(),expected,bytes,pages_,std::move(interior));
                    interior_stats_.certificates.fetch_add(1,std::memory_order_relaxed);
                }else observation.reset();
            }
        }
        Report(count);return matched;
    }
    std::shared_ptr<const SourceVersionProof> DetachComparison(const std::shared_ptr<const ByteObservation>&observation,const void*current,size_t bytes)override{
        if(!reuse_||!observation||observation->source_identity!=Identity()||observation->expected_bytes!=bytes||!Contains(current,bytes))return{};
        const auto*proof=dynamic_cast<const ReadProof*>(observation.get());
        if(!proof||!proof->Unchanged(current,bytes))return{};
        return std::make_shared<const SourceProof>(Identity(),bytes,pages_,proof->ticket);
    }
    std::shared_ptr<const SourceVersionProof> CaptureSourceVersion(const void*current,size_t bytes,void(*capture)(void*),void*context)override{
        if(!reuse_||!Contains(current,bytes)){capture(context);return{};}
        const bool pool=interior_compare_&&bytes>=32768&&bytes<=384*1024&&
                        pages_.HasUnalignedBoundary(current,bytes)&&SnapshotCaptureScope::Enabled();
        bool cooled=false;
        auto ticket=pages_.ObserveStable(current,bytes,[&]{
            if(cooled){
                const SnapshotCaptureScope scope(this,static_cast<const uint8_t*>(current),bytes,CapturePooledSnapshot);
                capture(context);
            }else capture(context);
        },pool?&cooled:nullptr);
        if(!ticket.coherent)return{};
        return std::make_shared<const SourceProof>(Identity(),bytes,pages_,std::move(ticket));
    }
    ByteObservationStats Stats()const noexcept override{
        return{comparisons_.load(),compared_bytes_.load(),predicted_.load(),predicted_bytes_.load(),deferred_.load(),untracked_.load(),misses_.load(),pages_.Faults(),pages_.MetadataBytes(),skipped_.load(),skipped_bytes_.load(),full_checks_.load(),full_check_bytes_.load()};
    }
};
} // namespace temp_recomp
#endif
