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
// Carried forward from runtime/xdk/owned_return_publication.h, added in 4a770d5.
// Owned publication after real native GPU result delivery. GPU workers publish
// immutable result metadata ONLY. Read/Wait/PublishReady are source-consumer
// operations,outside BackingLease;only that caller commits game words.
// Allocation ownership does not freeze bytes: source/prior words revalidate.
#pragma once
#include "../../runtime/guest_memory.h"
#include "../../runtime/guest_backing_lease.h"
#include "../../runtime/core/host_memory_writes.h"
#include "../../render/native_visibility_delivery.h"
#include "../../render/native_source_publication.h"
#include "source_visibility_report.h"
#include <array>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <span>
namespace xdk {
class OwnedReturnPublications final:public std::enable_shared_from_this<OwnedReturnPublications> {
public:
    static constexpr size_t Capacity=64,CopyCapacity=64;
    struct Copy {
        uint32_t source=0,destination=0,value=0,prior=0;
        mem::BackingMapToken mapping{};
    };
    class RoutingSpan {
        std::shared_ptr<const void>owner_;
        std::span<const Copy>copies_;
        uint32_t report_=0;
        SourcePublicationDependency publication_;
        friend class OwnedReturnPublications;
        RoutingSpan(std::shared_ptr<const void>owner,std::span<const Copy>copies,uint32_t report,SourcePublicationDependency publication):
            owner_(std::move(owner)),copies_(copies),report_(report),publication_(std::move(publication)){}
    public:
        RoutingSpan()=default;
        explicit operator bool()const noexcept{return bool(owner_);}
        std::span<const Copy>Copies()const noexcept{return copies_;}
        uint32_t ReportTarget()const noexcept{return report_;}
        const SourcePublicationDependency&Publication()const noexcept{return publication_;}
    };
    struct Ticket {
        std::shared_ptr<gpu::VisibilityResultState>result;
        SourcePublicationDependency publication;
        RoutingSpan routing; // Aliases immutable Batch metadata;no copied bytes.
    };
private:
    class Result final:public gpu::VisibilityResultState {
        std::weak_ptr<OwnedReturnPublications>owner_;
        uint64_t ticket_;
    public:
        Result(std::weak_ptr<OwnedReturnPublications>owner,uint64_t ticket):owner_(std::move(owner)),ticket_(ticket){}
        bool Publish(gpu::VisibilityResult value)noexcept override{
            if(auto owner=owner_.lock())return owner->GpuReady(ticket_,value);
            gpu::VisibilityResultState::Fail();return false;
        }
        bool Fail(std::exception_ptr error={})noexcept override{
            if(auto owner=owner_.lock())return owner->GpuFailure(ticket_,error);
            return gpu::VisibilityResultState::Fail(error);
        }
        std::optional<gpu::VisibilityResult>Read()override{
            if(auto value=gpu::VisibilityResultState::Read())return value;
            if(auto owner=owner_.lock())owner->Drive(ticket_);else gpu::VisibilityResultState::Fail();
            return gpu::VisibilityResultState::Read();
        }
        gpu::VisibilityResult Wait()override{
            for(;;){
                if(auto value=Read())return *value;
                if(auto owner=owner_.lock())owner->AwaitProgress(ticket_);else gpu::VisibilityResultState::Fail();
            }
        }
        void Commit(gpu::VisibilityResult value)noexcept{gpu::VisibilityResultState::Publish(value);}
        void Reject(std::exception_ptr error)noexcept{gpu::VisibilityResultState::Fail(error);}
    };
    struct Batch {
        std::array<Copy,CopyCapacity>copies{};
        std::array<mem::PhysicalAllocationOwner,CopyCapacity*2>owners;
        size_t count=0;
        uint64_t ticket=0;
        uint32_t report_target=0;
        mem::BackingMapToken report_mapping{};
        mem::PhysicalAllocationOwner report_owner;
        bool ready=false;
        gpu::VisibilityResult value{};
        std::shared_ptr<Result>result;
        explicit Batch(std::span<const Copy>input,uint32_t report):report_target(report){
            if(input.empty()||input.size()>CopyCapacity)throw std::invalid_argument("Owned return copy count");
            mem::BackingLease lease;
            for(size_t i=0;i<input.size();++i){
                const auto&copy=input[i];
                if((copy.source|copy.destination)&3u||!copy.mapping||
                   copy.mapping!=lease.PhysicalMappingToken(copy.source,4)||
                   copy.mapping!=lease.PhysicalMappingToken(copy.destination,4))
                    throw std::invalid_argument("Owned return copy mapping/alignment");
                owners[i*2]=lease.RetainPhysicalAllocation(copy.source,4);
                owners[i*2+1]=lease.RetainPhysicalAllocation(copy.destination,4);
                if(!owners[i*2]||!owners[i*2+1])throw std::invalid_argument("Owned return allocation unavailable");
                copies[i]=copy;
            }
            if(report_target){
                if((report_target&15u)||!lease.Contains(report_target,16)||Read(report_target+12)!=0xffffffffu)
                    throw std::invalid_argument("Owned return report target/sentinel");
                report_mapping=lease.PhysicalMappingToken(report_target,16);
                report_owner=lease.RetainPhysicalAllocation(report_target,16);
                if(!report_mapping||!report_owner)throw std::invalid_argument("Owned return report allocation unavailable");
                const uint64_t target=mem::PhysicalFromVirtualInline(report_target);
                for(const auto&copy:input)for(const auto at:{copy.source,copy.destination}){
                    const uint64_t physical=mem::PhysicalFromVirtualInline(at);
                    if(physical<target+16&&target<physical+4)throw std::invalid_argument("Owned report overlaps return-copy data");
                }
            }
            count=input.size();
        }
        static uint32_t Read(uint32_t at){uint32_t value;std::memcpy(&value,mem::Base()+at,4);return value;}
        uint32_t PriorValue(size_t before,uint32_t at)const{
            const auto physical=mem::PhysicalFromVirtualInline(at);
            for(size_t i=before;i;--i)if(mem::PhysicalFromVirtualInline(copies[i-1].destination)==physical)return copies[i-1].value;
            return Read(at);
        }
        static void Write(uint32_t at,uint32_t value){
            auto*destination=mem::Base()+at;auto write=temp_recomp::AdmitHostWrite(destination,4);std::memcpy(destination,&value,4);
        }
        void CommitCopies(){
            mem::BackingLease lease;
            if(report_target&&(!report_owner.Contains(lease,report_target,16)||
               report_mapping!=lease.PhysicalMappingToken(report_target,16)||Read(report_target+12)!=0xffffffffu))
                throw std::invalid_argument("Owned return report backing/ownership changed");
            // Validate the entire logical prefix before its first destination
            // write. Later copies may read an earlier copy through either alias.
            for(size_t i=0;i<count;++i){
                const auto&copy=copies[i];
                if(!owners[i*2].Contains(lease,copy.source,4)||!owners[i*2+1].Contains(lease,copy.destination,4)||
                   copy.mapping!=lease.PhysicalMappingToken(copy.source,4)||
                   copy.mapping!=lease.PhysicalMappingToken(copy.destination,4)||
                   PriorValue(i,copy.source)!=copy.value||PriorValue(i,copy.destination)!=copy.prior)
                    throw std::invalid_argument("Owned return allocation/content changed before publication");
            }
            for(size_t i=0;i<count;++i)Write(copies[i].destination,copies[i].value);
            if(report_target) WriteSourceVisibilityReport(report_target,value,Write);
        }
    };
    std::mutex mutex_;
    std::condition_variable idle_;
    std::array<std::shared_ptr<Batch>,Capacity>jobs_{};
    size_t first_=0,count_=0;
    uint64_t issued_=0;
    bool publishing_=false,failed_=false;
    std::exception_ptr failure_;
    std::shared_ptr<SourcePublicationProgress>progress_=std::make_shared<SourcePublicationProgress>();
    OwnedReturnPublications()=default;
    std::shared_ptr<Batch>Find(uint64_t ticket)const{
        if(!ticket)return {};
        const auto&job=jobs_[(ticket-1)%Capacity];
        return job&&job->ticket==ticket?job:nullptr;
    }
    bool MarkFailed(std::exception_ptr error={},uint64_t ticket=0)noexcept{
        std::array<std::shared_ptr<Result>,Capacity>results{};
        {
            std::lock_guard lock(mutex_);
            if(ticket){auto job=Find(ticket);if(failed_||!job||job->ready)return false;}
            if(!failed_){failed_=true;failure_=error;}
            error=failure_;
            for(size_t i=0;i<count_;++i)results[i]=jobs_[(first_+i)%Capacity]->result;
        }
        progress_->Fail();
        for(auto&result:results)if(result)result->Reject(error);
        idle_.notify_all();return true;
    }
    void Drive(uint64_t through=UINT64_MAX)noexcept{
        {
            std::lock_guard lock(mutex_);
            if(publishing_||!count_||(!failed_&&(!jobs_[first_]->ready||jobs_[first_]->ticket>through)))return;
            publishing_=true;
        }
        for(;;){
            std::shared_ptr<Batch>job;bool failed;std::exception_ptr error;
            {std::lock_guard lock(mutex_);job=jobs_[first_];failed=failed_;error=failure_;}
            if(failed)job->result->Reject(error);
            else{
                try{
                    job->CommitCopies();
                    progress_->Complete(job->ticket);
                    job->result->Commit(job->value);
                }catch(...){MarkFailed(std::current_exception());}
            }
            {
                std::lock_guard lock(mutex_);
                jobs_[first_].reset();first_=(first_+1)%Capacity;--count_;
            }
            idle_.notify_all(); // An earlier result need not wait for later CPU commits.
            job.reset(); // Release allocation owners outside the queue mutex.
            {
                std::lock_guard lock(mutex_);
                if(count_&&(failed_||(jobs_[first_]->ready&&jobs_[first_]->ticket<=through)))continue;
                publishing_=false;idle_.notify_all();return;
            }
        }
    }
    bool GpuReady(uint64_t ticket,gpu::VisibilityResult value)noexcept{
        {
            std::lock_guard lock(mutex_);auto job=Find(ticket);
            if(failed_||!job||job->ready)return false;
            job->value=value;job->ready=true;
        }
        // No game-word access,allocator lease or source callback on this thread.
        idle_.notify_all();return true;
    }
    void AwaitProgress(uint64_t ticket){
        std::unique_lock lock(mutex_);
        idle_.wait(lock,[&]{return failed_||!Find(ticket)||(!publishing_&&count_&&jobs_[first_]->ready);});
    }
    bool GpuFailure(uint64_t ticket,std::exception_ptr error)noexcept{
        if(!MarkFailed(error,ticket))return false;
        Drive();return true;
    }
public:
    static std::shared_ptr<OwnedReturnPublications>Create(){return std::shared_ptr<OwnedReturnPublications>(new OwnedReturnPublications);}
    const std::shared_ptr<SourcePublicationProgress>&Domain()const noexcept{return progress_;}
    // Called only by the owning graphics/source consumer,outside BackingLease.
    // The GPU retirement thread never calls this service.
    void PublishReady()noexcept{Drive();}
    ~OwnedReturnPublications(){Close();}
    // Stage before native result delivery is attached. This reserves only CPU
    // publication order;the supplied Result must be completed by a real GPU
    // result resolver. This class neither submits nor invents GPU completion.
    // A supplied original16-byte report is owned and published in the same
    // prefix: timestamp/sample words first and its ready word last. A zero
    // target selects copy-only publication;it makes no guest-report promise.
    Ticket Stage(std::span<const Copy>copies,uint32_t report_target=0){
        auto job=std::make_shared<Batch>(copies,report_target);
        std::lock_guard lock(mutex_);
        if(failed_)throw std::runtime_error("Owned return publication closed/failed");
        if(count_==Capacity)throw std::length_error("Owned return publication capacity");
        SourcePublicationProgress::Validate(issued_+1);
        job->ticket=issued_+1;job->result=std::make_shared<Result>(weak_from_this(),job->ticket);
        const size_t slot=(first_+count_)%Capacity;
        if(jobs_[slot])throw std::logic_error("Owned return publication slot still live");
        jobs_[slot]=job;++count_;++issued_;
        const SourcePublicationDependency publication{progress_,issued_};
        return {job->result,publication,RoutingSpan(job,{job->copies.data(),job->count},report_target,publication)};
    }
    SourcePublicationDependency Snapshot(){
        std::lock_guard lock(mutex_);return issued_?SourcePublicationDependency{progress_,issued_}:SourcePublicationDependency{};
    }
    void WaitThrough(uint64_t prefix){
        SourcePublicationProgress::Validate(prefix);std::shared_ptr<Result>result;
        {
            std::lock_guard lock(mutex_);
            if(prefix>issued_)throw std::invalid_argument("Unknown owned source publication prefix");
            if(auto job=Find(prefix))result=job->result;
        }
        if(result)(void)result->Wait();else progress_->Wait(prefix);
        if(!progress_->Ready(prefix))throw std::logic_error("Owned source publication remained pending");
    }
    size_t Pending(){std::lock_guard lock(mutex_);return count_;}
    bool Publishing(){std::lock_guard lock(mutex_);return publishing_;}
    // Call outside BackingLease,graphics callbacks and this queue's publication
    // worker. Cancellation poisons uncompleted promises and joins active CPU
    // publication;late native results cannot write guest data afterward.
    void Close()noexcept{
        MarkFailed();Drive();
        std::unique_lock lock(mutex_);idle_.wait(lock,[&]{return !publishing_;});
    }
};
} // namespace xdk
