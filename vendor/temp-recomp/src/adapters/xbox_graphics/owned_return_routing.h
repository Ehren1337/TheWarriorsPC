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
// Carried forward from runtime/xdk/owned_return_routing.h, added in 4a770d5.
// Source-only logical return words across command scopes. It cannot authorize
// geometry/texture/ordinary data reads. Reads take one completion snapshot and
// never publish bytes,wait on GPU,lock the owned queue or retire allocations.
#pragma once
#include "owned_return_publication.h"
#include <algorithm>
namespace xdk {
class OwnedReturnRouting final {
    using Span=OwnedReturnPublications::RoutingSpan;
    std::shared_ptr<SourcePublicationProgress>domain_;
    std::array<Span,OwnedReturnPublications::Capacity>spans_{};
    size_t first_=0,count_=0;
    uint64_t last_prefix_=0;
    uint64_t first_word_=UINT64_MAX,last_word_=0,first_report_=UINT64_MAX,last_report_=0;
    static uint64_t Physical(uint32_t at){return mem::PhysicalFromVirtualInline(at);}
    static bool Hit(uint64_t at,uint64_t bytes,uint64_t target,uint64_t extent){
        if(bytes>UINT64_MAX-at)throw std::invalid_argument("Owned routing extent overflow");
        return at<target+extent&&target<at+bytes;
    }
    bool ReportHit(uint32_t at,uint64_t bytes,uint64_t completed)const{
        if(!bytes)return false;const auto p=Physical(at);
        if(bytes>UINT64_MAX-p)throw std::invalid_argument("Owned routing extent overflow");
        if(p>=last_report_||p+bytes<=first_report_)return false;
        for(size_t i=0;i<count_;++i){
            const auto&span=spans_[(first_+i)%spans_.size()];
            if(span.Publication().prefix>completed&&span.ReportTarget()&&Hit(p,bytes,Physical(span.ReportTarget()),16))return true;
        }
        return false;
    }
    void Bounds(){
        first_word_=first_report_=UINT64_MAX;last_word_=last_report_=0;
        for(size_t i=0;i<count_;++i){
            const auto&span=spans_[(first_+i)%spans_.size()];
            for(const auto&copy:span.Copies()){const auto p=Physical(copy.destination);first_word_=std::min(first_word_,p);last_word_=std::max(last_word_,p+4);}
            if(span.ReportTarget()){const auto p=Physical(span.ReportTarget());first_report_=std::min(first_report_,p);last_report_=std::max(last_report_,p+16);}
        }
    }
public:
    explicit OwnedReturnRouting(const OwnedReturnPublications&queue):domain_(queue.Domain()){}
    OwnedReturnRouting(const OwnedReturnRouting&)=delete;
    OwnedReturnRouting&operator=(const OwnedReturnRouting&)=delete;
    size_t RetainedSpans()const noexcept{return count_;}
    bool Pending()const{return count_&&spans_[(first_+count_-1)%spans_.size()].Publication().prefix>domain_->CompletedPrefix();}
    // Safe source boundaries only:releasing a span may release real allocations.
    void PurgeReady(){
        const auto completed=domain_->CompletedPrefix();
        while(count_&&spans_[first_].Publication().prefix<=completed){spans_[first_]={};first_=(first_+1)%spans_.size();--count_;}
        Bounds();
    }
    void Append(Span span){
        if(!span||span.Publication().progress!=domain_)throw std::invalid_argument("Foreign/empty owned routing span");
        const auto completed=domain_->CompletedPrefix();
        if(span.Publication().prefix<=completed||span.Publication().prefix<=last_prefix_)throw std::invalid_argument("Stale/reused owned routing span");
        // Original report bytes are never a private future-word source. Aliases
        // involving them require actual publication before admitting this batch.
        for(const auto&copy:span.Copies()){
            if(ReportHit(copy.source,4,completed)||ReportHit(copy.destination,4,completed))
                throw std::invalid_argument("Owned return copy aliases pending report");
        }
        if(span.ReportTarget())for(size_t i=0;i<count_;++i){
            const auto&prior=spans_[(first_+i)%spans_.size()];if(prior.Publication().prefix<=completed)continue;
            const auto p=Physical(span.ReportTarget());
            if(prior.ReportTarget()&&Hit(p,16,Physical(prior.ReportTarget()),16))throw std::invalid_argument("Owned report target reused before publication");
            for(const auto&copy:prior.Copies())if(Hit(p,16,Physical(copy.source),4)||Hit(p,16,Physical(copy.destination),4))
                throw std::invalid_argument("Owned report aliases pending copy");
        }
        PurgeReady();
        if(count_==spans_.size())throw std::length_error("Owned routing capacity");
        last_prefix_=span.Publication().prefix;spans_[(first_+count_)%spans_.size()]=std::move(span);++count_;Bounds();
    }
    // Exact earlier prefix for ordinary data/report dependencies. Waiting this
    // prefix must not wait for later unrelated GPU jobs.
    uint64_t RequiredPrefix(uint32_t at,uint64_t bytes,bool reports_only=false)const{
        if(!bytes)return 0;const auto completed=domain_->CompletedPrefix(),p=Physical(at);
        if(bytes>UINT64_MAX-p)throw std::invalid_argument("Owned routing extent overflow");
        // Bounds only exclude impossible dependencies. Keep the acquire/failure
        // check above and the exact newest-prefix search for every possible hit.
        // Completed-but-retained spans may widen these bounds, never narrow them.
        const bool copies=!reports_only&&p<last_word_&&p+bytes>first_word_;
        const bool reports=p<last_report_&&p+bytes>first_report_;
        if(!copies&&!reports)return 0;
        for(size_t i=count_;i;--i){
            const auto&span=spans_[(first_+i-1)%spans_.size()];if(span.Publication().prefix<=completed)continue;
            if(reports&&span.ReportTarget()&&Hit(p,bytes,Physical(span.ReportTarget()),16))return span.Publication().prefix;
            if(copies)for(const auto&copy:span.Copies())if(Hit(p,bytes,Physical(copy.destination),4))return span.Publication().prefix;
        }
        return 0;
    }
    uint64_t ReportAdmissionPrefix(uint32_t target)const{
        const auto completed=domain_->CompletedPrefix(),p=Physical(target);
        for(size_t i=count_;i;--i){
            const auto&span=spans_[(first_+i-1)%spans_.size()];if(span.Publication().prefix<=completed)continue;
            if(span.ReportTarget()&&Hit(p,16,Physical(span.ReportTarget()),16))return span.Publication().prefix;
            for(const auto&copy:span.Copies())if(Hit(p,16,Physical(copy.source),4)||Hit(p,16,Physical(copy.destination),4))return span.Publication().prefix;
        }
        return 0;
    }
    bool ReportOverlaps(uint32_t at,uint64_t bytes)const{return ReportHit(at,bytes,domain_->CompletedPrefix());}
    bool Overlaps(uint32_t at,uint64_t bytes)const{
        if(!bytes)return false;const auto completed=domain_->CompletedPrefix();if(ReportHit(at,bytes,completed))return true;
        const auto p=Physical(at);if(bytes>UINT64_MAX-p)throw std::invalid_argument("Owned routing extent overflow");
        if(p>=last_word_||p+bytes<=first_word_)return false;
        for(size_t i=0;i<count_;++i){const auto&span=spans_[(first_+i)%spans_.size()];if(span.Publication().prefix<=completed)continue;
            for(const auto&copy:span.Copies())if(Hit(p,bytes,Physical(copy.destination),4))return true;}
        return false;
    }
    template<class Read>uint32_t ReadWord(uint32_t at,Read&&actual)const{
        const auto completed=domain_->CompletedPrefix();
        if(ReportHit(at,4,completed))throw std::logic_error("Original report bytes require completed publication");
        const auto p=Physical(at);
        if(p>=first_word_&&p<last_word_)for(size_t i=count_;i;--i){
            const auto&span=spans_[(first_+i-1)%spans_.size()];if(span.Publication().prefix<=completed)continue;
            const auto copies=span.Copies();
            for(size_t j=copies.size();j;--j)if(Physical(copies[j-1].destination)==p)return copies[j-1].value;
        }
        return actual(at);
    }
};
} // namespace xdk
