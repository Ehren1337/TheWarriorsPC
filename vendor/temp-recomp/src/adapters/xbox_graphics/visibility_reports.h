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
// Carried forward from runtime/xdk/visibility_reports.h, added in 4a770d5.
#pragma once
#include "../../render/native_visibility_delivery.h"
#include "../../render/native_source_publication.h"
#include "source_visibility_report.h"
#include <array>
#include <span>
#include <stdexcept>
namespace xdk {
enum class VisibilityPacket {None,Begin,End};
inline VisibilityPacket ReadVisibilityPacket(std::span<const uint32_t>w){
    if(w.size()!=3)return VisibilityPacket::None;
    if(w[0]==0x817c8&&w[1]==1&&w[2]==1)return VisibilityPacket::Begin;
    if(w[0]==0x817cc&&w[1]==0&&(w[2]>>24)==1&&(w[2]&15)==0)return VisibilityPacket::End;
    return VisibilityPacket::None;
}
// Source report bytes are published only after their native GPU result is ready.
// Queue tokens and source report addresses are separate identities.
class VisibilityReports {
    struct Entry {
        uint32_t target=0;gpu::VisibilityReport report;uint64_t sequence=0;
        std::shared_ptr<gpu::VisibilityResultState>owned;
        SourcePublicationDependency original_publication;
    };
    std::array<Entry,gpu::kVisibilityReportCapacity>entries_{};
    unsigned first_=0,count_=0;bool active_=false;
    uint64_t issued_=0,retired_=0;
    std::shared_ptr<SourcePublicationProgress>publication_;
    uint64_t NextSequence()const{SourcePublicationProgress::Validate(issued_+1);return issued_+1;}
    template<class Backend>std::optional<gpu::VisibilityResult>ReadEntry(const Entry&e,Backend&b){
        try{
            if(!e.owned)return b.ReadVisibilityReport(e.report);
            auto value=e.owned->Read();
            if(value&&!e.original_publication.Ready())throw std::logic_error("Owned native result preceded original report publication");
            return value;
        }catch(...){if(publication_)publication_->Fail();throw;}
    }
    template<class Backend>void WaitEntry(const Entry&e,Backend&b){
        try{if(e.owned)(void)e.owned->Wait();else b.WaitVisibilityReport(e.report);}
        catch(...){if(publication_)publication_->Fail();throw;}
    }
    template<class Backend,class Publish>void JoinReusedOwnedTarget(uint32_t target,Backend&b,Publish&&publish){
        bool owned=false;
        for(unsigned i=0;i<count_;++i){const auto&e=entries_[(first_+i)%entries_.size()];owned|=e.target==target&&bool(e.owned);}
        if(!owned)return;
        for(;;){
            bool present=false;for(unsigned i=0;i<count_;++i)present|=entries_[(first_+i)%entries_.size()].target==target;
            if(!present)return;
            WaitEntry(entries_[first_],b);Poll(b,publish,true);
        }
    }
    template<class Publish>void PublishFront(const gpu::VisibilityResult&value,Publish&&publish){
        auto&e=entries_[first_];
        try{
            // Owned delivery already wrote the original report ready word LAST.
            // Bookkeeping retirement must NEVER publish those bytes a second time.
            if(e.owned){if(!e.original_publication.progress||!e.original_publication.Ready())throw std::logic_error("Owned original report is not published");}
            else publish(e.target,value);
        }catch(...){if(publication_)publication_->Fail();throw;}
        retired_=e.sequence;if(publication_)publication_->Complete(retired_);
        e={};first_=(first_+1)%entries_.size();--count_;
    }
    template<class Backend,class Publish>void DrainThrough(uint64_t prefix,Backend&b,Publish&&publish){
        while(count_&&entries_[first_].sequence<=prefix){
            auto&e=entries_[first_];auto value=ReadEntry(e,b);
            if(!value){WaitEntry(e,b);value=ReadEntry(e,b);}
            if(!value)throw std::runtime_error("Waited visibility publication result unavailable");
            PublishFront(*value,publish);
        }
    }
    template<class Backend,class Publish>void DrainQueued(Backend&b,Publish&&publish){
        if(!count_)return;
        // Keep the ordered native-query fast path. A later GPU result does not
        // join independent earlier CPU delivery/publication resolvers.
        WaitEntry(entries_[(first_+count_-1)%entries_.size()],b);Poll(b,publish,true);
        if(count_)DrainThrough(issued_,b,publish);
    }
public:
    unsigned Outstanding()const{return count_;}
    // Snapshot only reports already submitted at this source fence. A later
    // query must neither delay that fence nor satisfy its publication promise.
    SourcePublicationDependency SnapshotPublication(){
        if(!count_)return {};
        if(!publication_){publication_=std::make_shared<SourcePublicationProgress>();if(retired_)publication_->Complete(retired_);}
        return {publication_,issued_};
    }
    bool OwnsPublication(const SourcePublicationDependency&dependency)const{
        return dependency.progress&&dependency.progress==publication_;
    }
    template<class Backend,class Publish>void DrainPublication(const SourcePublicationDependency&dependency,Backend&b,Publish&&publish){
        dependency.Validate();
        if(!OwnsPublication(dependency)||dependency.prefix>issued_)throw std::invalid_argument("Unknown visibility publication prefix");
        DrainThrough(dependency.prefix,b,publish);
        if(!dependency.Ready())throw std::runtime_error("Visibility publication prefix left pending");
    }
    template<class Backend,class Publish>void Poll(Backend&b,Publish&&publish,bool order_cpu=false){
        while(count_){
            auto&e=entries_[first_];auto value=ReadEntry(e,b);
            if(!value&&order_cpu&&!e.owned){b.OrderVisibilityReads();value=ReadEntry(e,b);}
            if(!value)return;
            PublishFront(*value,publish);
        }
    }
    template<class Backend,class Publish>void Begin(Backend&b,Publish&&publish){
        if(!b.SupportsVisibilityReports())throw std::logic_error("Required native visibility backend unavailable");
        Poll(b,publish);
        if(count_==entries_.size()){WaitEntry(entries_[first_],b);Poll(b,publish);}
        if(count_==entries_.size())throw std::length_error("Native visibility queue retirement failed");
        b.BeginVisibilityReport();active_=true;
    }
    template<class Backend,class Publish>void End(uint32_t target,Backend&b,Publish&&publish){
        if(!active_||!target||(target&15))throw std::invalid_argument("Visibility report target/scope invalid");
        Poll(b,publish);
        JoinReusedOwnedTarget(target,b,publish);
        // Reuse decisions require an observed CPU reply,not an asynchronous
        // probe that has merely been queued. This barrier does not wait on GPU work.
        for(unsigned i=0;i<count_;++i)if(entries_[(first_+i)%entries_.size()].target==target){Poll(b,publish,true);break;}
        for(unsigned i=0;i<count_;++i)if(entries_[(first_+i)%entries_.size()].target==target)
            throw std::invalid_argument("Source visibility report reused before GPU completion");
        if(count_==entries_.size())throw std::length_error("Native visibility result queue full");
        const auto sequence=NextSequence();const auto report=b.EndVisibilityReport();
        entries_[(first_+count_)%entries_.size()]={target,report,sequence};issued_=sequence;++count_;active_=false;
        Poll(b,publish);
    }
    // Call BEFORE staging a new owned batch at this target,and outside any
    // BackingLease. The game may observe original ready and reuse its address
    // just before host bookkeeping retires. Join that exact owned prefix instead
    // of treating this publication/bookkeeping window as an invalid reuse.
    template<class Backend,class Publish>void PrepareOwnedEnd(uint32_t target,Backend&b,Publish&&publish){
        if(!active_||!target||(target&15))throw std::invalid_argument("Owned visibility target/scope invalid");
        Poll(b,publish);
        JoinReusedOwnedTarget(target,b,publish);
        for(unsigned i=0;i<count_;++i)if(entries_[(first_+i)%entries_.size()].target==target){Poll(b,publish,true);break;}
        if(!CanEndUnpublished(target))throw std::invalid_argument("Owned visibility target capacity/reuse invalid");
    }
    // result/publication must be the same Stage ticket for this original target.
    // The provided native owner commits copies and report bytes;this table only
    // retires their source-fence promise,never reads a second native report ID.
    template<class Backend,class Publish>void EndOwned(uint32_t target,Backend&b,
        std::shared_ptr<gpu::VisibilityResultState>result,SourcePublicationDependency original,Publish&&publish){
        auto binding=gpu::VisibilityResultBinding::Claim(result);
        original.Validate();
        if(!original.progress||!b.SupportsOwnedVisibilityResults()||!CanEndUnpublished(target))
            throw std::invalid_argument("Owned visibility publication/backend/target invalid");
        const auto sequence=NextSequence();b.EndVisibilityReportInto(std::move(binding));
        entries_[(first_+count_)%entries_.size()]={target,{},sequence,std::move(result),std::move(original)};
        issued_=sequence;++count_;active_=false;Poll(b,publish);
    }
    // Close/submit without publishing any older result. The caller keeps the
    // original copy-before-report publication boundary after real GPU completion.
    bool CanEndUnpublished(uint32_t target)const{
        if(!active_||!target||(target&15)||count_==entries_.size())return false;
        for(unsigned i=0;i<count_;++i)if(entries_[(first_+i)%entries_.size()].target==target)return false;
        return true;
    }
    template<class Backend>gpu::VisibilityReport EndUnpublished(uint32_t target,Backend&b){
        if(!CanEndUnpublished(target))throw std::invalid_argument("Unpublished visibility scope/capacity/reuse invalid");
        const auto sequence=NextSequence();const auto report=b.EndVisibilityReport();
        entries_[(first_+count_)%entries_.size()]={target,report,sequence};issued_=sequence;++count_;active_=false;return report;
    }
    // Wait for the oldest ended report only, then write it and any later ones that are ready. The GPU finishes them
    // in order, so a title waiting for one result waits no longer than that result needs.
    template<class Backend,class Publish>void WaitOldest(Backend&b,Publish&&publish){
        if(!count_)return;
        DrainThrough(entries_[first_].sequence,b,publish);
        Poll(b,publish);
    }
    // Retire older queued reports without ending a newer active query.
    template<class Backend,class Publish>void DrainPending(Backend&b,Publish&&publish){
        DrainQueued(b,publish);
    }
    // Transfer a closed native report to the caller's bounded ordered journal.
    // Global queued results must not be silently reordered across that journal.
    template<class Backend>gpu::VisibilityReport EndRetained(uint32_t target,Backend&b){
        if(!active_||!target||(target&15))throw std::invalid_argument("Visibility report target/scope invalid");
        if(count_)throw std::logic_error("Mixed native visibility completion ownership");
        const auto report=b.EndVisibilityReport();active_=false;return report;
    }
    template<class Backend,class Publish>void Drain(Backend&b,Publish&&publish){
        if(active_){const auto report=b.EndVisibilityReport();b.WaitVisibilityReport(report);
            if(!b.ReadVisibilityReport(report))throw std::runtime_error("Active visibility scope did not retire");active_=false;}
        DrainQueued(b,publish);
    }
};
}
