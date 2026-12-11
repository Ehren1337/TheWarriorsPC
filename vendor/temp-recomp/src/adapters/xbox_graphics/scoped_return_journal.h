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
// Scoped return publication carried forward from runtime/xdk/native_return_links.inc.
// This journal is serialized by its caller. Host supplies the live backend,
// mapping/lease types, guest word access, earlier publication, and the existing
// policy. Capacity must agree with the inline storage (16 or 64 entries).
#pragma once

#include "../../render/native_device_progress.h"
#include "../../render/native_source_publication.h"
#include "../../profiling/native_trace.h"
#include "source_visibility_report.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

namespace xdk {

template<class Host>
class ScopedReturnJournal {
public:
    struct ConstantSpan {
        const ScopedReturnJournal*owner=nullptr;
        uint64_t sequence=0;
        uint32_t buffer=0,tail=0,source=0,continuation=0,jump=0,jump_head=0;
        typename Host::MappingToken mapping{};
    };
    struct NativeReturnCopy {
        uint32_t source=0,destination=0,value=0,prior=0;
        typename Host::MappingToken mapping{};
    };
    struct NativeReturnReport {
        uint32_t destination;
        typename Host::MappingToken mapping;
        gpu::VisibilityReport identity;
    };
    struct NativeReturnFence {
        gpu::GpuWorkMarker marker;
        void(*publish)();
    };
    // The journal tags the active member in two bitmasks. The copy, report and
    // fence are trivially copyable and only the selected member is read.
    union NativeReturnWrite {
        NativeReturnCopy copy;
        NativeReturnReport report;
        NativeReturnFence fence;
        NativeReturnWrite():copy{}{}
        explicit NativeReturnWrite(NativeReturnCopy value):copy(value){}
        explicit NativeReturnWrite(NativeReturnReport value):report(value){}
        explicit NativeReturnWrite(NativeReturnFence value):fence(value){}
    };
    static_assert(sizeof(NativeReturnWrite)==sizeof(NativeReturnCopy));
private:
    // Most command walks never queue a return. Keep the same inline storage
    // but construct its entries only when the first append is accepted.
    // A nonzero count always refers to initialized storage.
    std::optional<std::array<NativeReturnWrite,64>> writes_;
    uint32_t count_=0; // Never exceeds the 64 inline entries.
    bool failed_=false;
    const bool bounded_=Host::BoundsEnabled();
    typename Host::Backend*backend_=nullptr;
    std::shared_ptr<xdk::SourcePublicationProgress>publication_;
    uint64_t next_sequence_=0;
    uint64_t report_mask_=0,fence_mask_=0;
    static uint64_t RecordBit(size_t index){return uint64_t{1}<<index;}
    bool IsReport(size_t index)const{return (report_mask_&RecordBit(index))!=0;}
    bool IsFence(size_t index)const{return (fence_mask_&RecordBit(index))!=0;}
    uint32_t Destination(size_t index)const{
        const auto& write=(*writes_)[index];
        return IsReport(index)?write.report.destination:write.copy.destination;
    }
    // Pending positions form a contiguous suffix of all accepted appends.
    uint64_t Sequence(size_t index)const{return next_sequence_-count_+index+1;}
    void Clear(){
        count_=0;
        report_mask_=fence_mask_=0;
        backend_=nullptr;
    }
    // Conservative rejection only. A possible hit still uses the original
    // exact scan;these ranges neither own memory nor authorize publication.
    uint64_t first_=UINT64_MAX,last_=0,report_first_=UINT64_MAX,report_last_=0;
    void Healthy()const{if(failed_)throw std::runtime_error("Native source completion failed");}
public:
    ScopedReturnJournal()=default;
    ScopedReturnJournal(const ScopedReturnJournal&)=delete;
    ScopedReturnJournal&operator=(const ScopedReturnJournal&)=delete;
    ~ScopedReturnJournal(){if(publication_)publication_->Fail();}
    bool Pending()const{return count_!=0;}
    bool AllowsDirectSourceRead() const noexcept { return !count_ && !failed_; }
    bool CopiesPending()const{
        Healthy();
        return count_!=0&&!(report_mask_|fence_mask_);
    }
    std::array<size_t,3> TraceCounts()const{
        std::array<size_t,3> counts{};
        for(size_t i=0;i<count_;++i)++counts[IsFence(i)?2:(IsReport(i)?1:0)];
        return counts;
    }
    size_t Capacity()const{return Host::Capacity();}
    bool Full()const{return count_==Capacity();}
    bool ReportOverlaps(uint32_t at,uint64_t bytes)const{
        if(!report_mask_||!bytes)return false;
        const uint64_t begin=Host::PhysicalAddress(at);
        if(bounded_&&begin+bytes>=begin&&(begin>=report_last_||begin+bytes<=report_first_))return false;
        for(size_t i=0;i<count_;++i)if(IsReport(i)){const uint64_t target=Host::PhysicalAddress((*writes_)[i].report.destination);
            if(begin<target+16&&target<begin+bytes)return true;}
        return false;
    }
    bool Overlaps(uint32_t at,uint64_t bytes)const{
        if(!count_||!bytes)return false;
        const uint64_t begin=Host::PhysicalAddress(at);
        if(bounded_&&begin+bytes>=begin&&(begin>=last_||begin+bytes<=first_))return false;
        for(size_t i=0;i<count_;++i){if(IsFence(i))continue;const uint64_t target=Host::PhysicalAddress(Destination(i));
            if(begin<target+(IsReport(i)?16:4)&&target<begin+bytes)return true;}
        return false;
    }
    uint32_t Read(uint32_t at)const{
        Healthy();
        if(!count_)return Host::ReadEarlierWord(at);
        if(ReportOverlaps(at,4))throw std::logic_error("Native report bytes require completion before routing");
        const auto physical=Host::PhysicalAddress(at);
        if(bounded_&&(physical<first_||physical>=last_))return Host::ReadEarlierWord(at);
        for(size_t i=count_;i;--i)if(!((report_mask_|fence_mask_)&RecordBit(i-1))){
            const auto& copy=(*writes_)[i-1].copy;
            if(Host::PhysicalAddress(copy.destination)==physical)return copy.value;
        }
        return Host::ReadEarlierWord(at);
    }
    void ForEachCopy(auto&& consume)const{
        if(!CopiesPending())throw std::logic_error("Owned transfer requires only return copies");
        for(size_t i=0;i<count_;++i)consume((*writes_)[i].copy);
    }
    void RelinquishOwnedCopies(){
        if(!CopiesPending())throw std::logic_error("Owned transfer requires only return copies");
        Clear(); // Old borrowed-span authority expires.
    }
    uint64_t Append(NativeReturnCopy copy){
        return AppendRecord(NativeReturnWrite(copy),copy.destination,4);
    }
    void AppendReport(uint32_t destination,typename Host::MappingToken mapping,gpu::VisibilityReport report){
        if(!report.value)throw std::invalid_argument("Invalid retained native visibility identity");
        AppendRecord(NativeReturnWrite(NativeReturnReport{destination,mapping,report}),destination,16);
    }
private:
    uint64_t AppendRecord(NativeReturnWrite write,uint32_t destination,uint32_t bytes){
        Healthy();
        if(Full())throw std::length_error("Native command return journal is full");
        const auto current=Host::CurrentBackend();
        if(!current||(count_&&backend_!=current))throw std::logic_error("Native return backend changed before append");
        if(!bytes&&!publication_)throw std::logic_error("Source fence publication owner missing");
        xdk::SourcePublicationProgress::Validate(next_sequence_+1);
        if(!writes_)writes_.emplace();
        if(!count_)backend_=current;
        if(bounded_){
            if(!count_){first_=report_first_=UINT64_MAX;last_=report_last_=0;}
            if(bytes){
                const uint64_t at=Host::PhysicalAddress(destination),end=at+bytes;
                first_=std::min(first_,at);last_=std::max(last_,end);
                if(bytes==16){report_first_=std::min(report_first_,at);report_last_=std::max(report_last_,end);}
            }
        }
        if(!bytes)fence_mask_|=RecordBit(count_);
        if(bytes==16)report_mask_|=RecordBit(count_);
        (*writes_)[count_++]=write;
        return ++next_sequence_;
    }
public:
    // This authority exists only while the exact original return copy is
    // pending. Mapping tokens alone never establish allocation/content ownership.
    bool BorrowsConstantBody(const ConstantSpan&span)const{
        Healthy();
        if(span.owner!=this||!span.sequence||!span.mapping||span.tail<=span.buffer||
           !backend_||Host::CurrentBackend()!=backend_)return false;
        const uint64_t begin=Host::PhysicalAddress(span.buffer),tail=Host::PhysicalAddress(span.tail);
        if(tail<=begin||tail-begin!=uint64_t(span.tail)-span.buffer)return false;
        bool found=false;
        for(size_t i=0;i<count_;++i){
            if(IsFence(i))continue;
            const bool report=IsReport(i);
            const uint64_t at=Host::PhysicalAddress(Destination(i)),bytes=report?16:4;
            if(begin<at+bytes&&at<tail)return false;
            const uint64_t sequence=Sequence(i);
            if(sequence>span.sequence&&tail<at+bytes&&at<tail+4)return false;
            if(sequence==span.sequence&&!report){
                const auto& copy=(*writes_)[i].copy;
                found=copy.source==span.source&&copy.destination==span.tail&&
                    copy.value==span.continuation&&copy.mapping==span.mapping;
            }
        }
        return found;
    }
    xdk::SourcePublicationDependency NextFencePublication(){
        Healthy();if(!Pending())throw std::logic_error("Source fence publication without pending data");
        xdk::SourcePublicationProgress::Validate(next_sequence_+1);
        if(!publication_)publication_=std::make_shared<xdk::SourcePublicationProgress>();
        return {publication_,next_sequence_+1};
    }
    void AppendFence(gpu::GpuWorkMarker marker,const xdk::SourcePublicationDependency&dependency,void(*publish)()){
        dependency.Validate();
        if(!publish||dependency.progress!=publication_||dependency.prefix!=next_sequence_+1)
            throw std::logic_error("Source fence publication sequence/owner changed");
        AppendRecord(NativeReturnWrite(NativeReturnFence{marker,publish}),0,0);
    }
    void Drain(const char* reason="direct drain",gpu::VisibilityReport closed_query={}){
        Healthy();
        if(!count_)return;
        if(closed_query.value&&!CopiesPending())throw std::invalid_argument("Query checkpoint requires only preceding return copies");
        Host::DrainEarlier(); // Earlier CPU copies precede this local journal.
        TEMP_XBE_ZONE("Native command return batch completion");
        TEMP_XBE_ZONE_TEXT(reason,std::strlen(reason));
        const bool reports=report_mask_!=0;
        try{
            if(!backend_||Host::CurrentBackend()!=backend_)throw std::logic_error("Native return backend changed before completion");
            std::array<gpu::VisibilityResult,64>results{};
            auto retire=[&](size_t first,size_t end){
                // Only results covered by this real native checkpoint are read.
                // No renderer/GPU wait or callback executes under the backing lease.
                for(size_t i=first;i<end;++i)if(IsReport(i)){
                    const auto report=(*writes_)[i].report.identity;
                    backend_->WaitVisibilityReport(report);
                    auto value=backend_->ReadVisibilityReport(report);
                    if(!value)throw std::runtime_error("Completed native visibility result unavailable");
                    results[i]=*value;
                }
                typename Host::BackingLease lease;
                for(size_t i=first;i<end;++i){const auto&w=(*writes_)[i];
                    if(IsFence(i))throw std::logic_error("Unretired source fence inside publication prefix");
                    if(IsReport(i)){
                        const auto& report=w.report;
                        const auto address=report.destination;
                        if(!report.mapping||report.mapping!=lease.PhysicalMappingToken(address,16)||!lease.Contains(address,16)||Host::ReadWord(address+12)!=0xffffffffu)
                            throw std::invalid_argument("Native visibility backing/ownership changed before publication");
                        xdk::WriteSourceVisibilityReport(address,results[i],Host::WriteWord);
                    }else{
                        const auto& copy=w.copy;
                        if(!copy.mapping||copy.mapping!=lease.PhysicalMappingToken(copy.source,4)||copy.mapping!=lease.PhysicalMappingToken(copy.destination,4)||
                           !lease.Contains(copy.source,4)||!lease.Contains(copy.destination,4)||Host::ReadWord(copy.source)!=copy.value||Host::ReadWord(copy.destination)!=copy.prior)
                            throw std::invalid_argument("Native command return backing/content changed before publication");
                        Host::WriteWord(copy.destination,copy.value);
                    }
                }
            };
            size_t first=0;
            for(size_t i=0;i<count_;++i)if(IsFence(i)){
                const auto& fence=(*writes_)[i].fence;
                // Waiting on this marker must exclude every later GPU checkpoint.
                backend_->WaitGpuWorkMarker(fence.marker);retire(first,i);
                publication_->Complete(Sequence(i));fence.publish();first=i+1;
            }
            // Trailing work has no earlier source-fence promise. Its original
            // full completion/reclamation boundary remains,after prior acks.
            if(closed_query.value)Host::CompleteQuery(*backend_,closed_query);
            else backend_->Flush();
            retire(first,count_);
            if(publication_)publication_->Complete(next_sequence_);
            Clear();
        }catch(...){if(publication_)publication_->Fail();if(reports||publication_||closed_query.value)failed_=true;throw;}
    }
};

} // namespace xdk
