#pragma once
// Ordered presentation owner carried forward from the bundled runtime's
// xdk/source_presentation_3925.h, including temp-recomp changes.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "native_completion.h"
#include "../runtime/shutdown_state.h"
#include <condition_variable>
#include <memory>
#include <mutex>

namespace temp_recomp {
struct SourcePresentationFlip { uint32_t kind = 0, physical = 0; };
// One ordered consumer owns a delivered GPU boundary until display and source
// CPU publication finish. Payloads contain no borrowed CPU context or pixels.
class SourcePresentationQueue {
public:
    using Queue=temp_recomp::OrderedCompletion<SourcePresentationFlip,5>;
    struct Canceled{};
private:
    std::shared_ptr<Queue>queue_=std::make_shared<Queue>();
    std::mutex mutex_;
    std::condition_variable tick_;
    uint64_t ticks_=0,granted_=0,finished_=0;
    uint32_t interval_=0;
    bool field_=false,waiting_=false,closed_=false;
public:
    static std::shared_ptr<SourcePresentationQueue> RequireOwner(std::shared_ptr<SourcePresentationQueue> owner) {
        if (ShutdownRequested()) throw ShutdownCancellation{};
        if (!owner) throw std::logic_error("Older native presentation before device initialization");
        return owner;
    }
    template<class Submit>void Insert(SourcePresentationFlip request,Submit submit){
        if(request.kind!=0x300&&request.kind!=0x304)throw std::invalid_argument("Invalid older source flip method");
        auto ticket=queue_->Reserve(request);
        if (!ticket) {
            if (queue_->Closed() && ShutdownRequested()) throw ShutdownCancellation{};
            throw std::runtime_error("Older source presentation queue full or closed");
        }
        try{submit(temp_recomp::CompletionMarker{queue_,*ticket});}
        catch(...){queue_->Complete(*ticket,false);throw;}
    }
    void Pulse(bool field){
        std::unique_lock lock(mutex_);++ticks_;field_=field;
        if(!waiting_||closed_||(interval_==2&&field_))return;
        waiting_=false;const auto grant=granted_=ticks_;tick_.notify_all();
        // The original interrupt consumes its selected flip before publishing
        // the event/callback. No graphics/allocator lock spans this wait.
        tick_.wait(lock,[&]{return closed_||finished_>=grant;});
    }
    template<class Prepare>uint64_t WaitField(Prepare prepare){
        std::unique_lock lock(mutex_);const auto entered=ticks_;
        if(closed_)throw Canceled{};
        interval_=prepare();waiting_=true;
        tick_.wait(lock,[&]{return closed_||granted_>entered;});
        if(closed_)throw Canceled{};
        return granted_;
    }
    void FinishField(uint64_t grant){
        std::lock_guard lock(mutex_);
        if(!grant||grant!=granted_||finished_>=grant)throw std::logic_error("Invalid older native field publication");
        finished_=grant;tick_.notify_all();
    }
    template<class Deliver>void Run(Deliver deliver){
        for(;;){
            auto next=queue_->WaitPop();
            if(next.outcome==temp_recomp::CompletionOutcome::Closed)return;
            if(next.outcome!=temp_recomp::CompletionOutcome::Ready)throw std::runtime_error("Older native frame GPU completion failed");
            try{deliver(next.payload,temp_recomp::CompletionMarker{queue_,next.ticket},*this);}
            catch(...){Close();throw;}
            if(!queue_->Acknowledge(next.ticket)){
                if(queue_->Closed())return;
                throw std::runtime_error("Older native frame acknowledgement failed");
            }
        }
    }
    void Close(){
        {std::lock_guard lock(mutex_);closed_=true;tick_.notify_all();}
        queue_->Close();
    }
    bool Closed()const{return queue_->Closed();}
};
}  // namespace temp_recomp
