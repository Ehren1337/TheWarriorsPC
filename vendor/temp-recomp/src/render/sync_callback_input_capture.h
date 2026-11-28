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
// Carried forward from the project's bundled runtime/gpu/sync_callback_input_capture.h.
// Bounded producer callback receipts, anchored to the completed consumer clock.
// Included only by capture-enabled sources. No GPU operations or pixel buffers.
#pragma once
#include "consumer_input_capture.h"
#include "../runtime/core/callback_capture_scope.h"
#include "kernel_signal_input_capture.h"
#include <mutex>
#include <thread>
namespace temp_recomp {
class SyncCallbackInputTrace final : public std::enable_shared_from_this<SyncCallbackInputTrace> {
    using Writer=archive_detail::Writer;
    struct Call { uint32_t id,parent,flags,function,context; };
    std::filesystem::path root_;
    std::shared_ptr<ConsumerInputClock> clock_;
    std::ofstream file_;
    std::mutex mutex_;
    std::vector<Call> stack_;
    std::thread::id thread_;
    uint32_t session_=0,events_=0,calls_=0,returns_=0,last_sequence_=0;
    size_t used_=0,limit_;
    KernelSignalInputTrace kernel_trace_;
    bool active_=false,finished_=false,locked_=false;
    void Raw(std::span<const uint8_t> bytes) {
        file_.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        if(!file_) throw std::runtime_error("Synchronous callback receipt write failed");
        used_+=bytes.size();
    }
    void Unlock() noexcept {
        if(locked_){std::error_code error;std::filesystem::remove(root_/"sync-callbacks.lock",error);locked_=false;}
    }
    void FinishLocked(uint32_t reason) noexcept {
        if(!active_)return;
        try {
            if(!kernel_trace_.Finish(reason)&&reason==0)reason=2;
            Writer w(48);w(++events_,uint32_t(0xffffffff),calls_,returns_,reason,uint32_t(stack_.size()),
                           uint32_t(0),session_,last_sequence_,uint32_t(0),uint32_t(0),uint32_t(0));
            Raw(w.bytes);file_.close();if(!file_)throw std::runtime_error("Callback receipt close failed");
            active_=false;finished_=true;
            if(reason==0)std::filesystem::rename(root_/"sync-callbacks.partial",root_/"sync-callbacks.bin");
        } catch(...) {active_=false;finished_=true;file_.close();}
        Unlock();
    }
    uint32_t Sequence() {
        const auto stamp=clock_->value.load(std::memory_order_acquire);
        const auto seq=uint32_t(stamp);
        if(uint32_t(stamp>>32)!=session_||!seq||(seq&ConsumerInputClock::ExecutingCompletion)||seq<last_sequence_)
            throw std::runtime_error("Callback consumer anchor unavailable or changed");
        last_sequence_=seq;return seq;
    }
    void Event(uint32_t kind,const Call&call,uint32_t sequence,uint32_t status) {
        Writer w(48);w(++events_,kind,call.id,call.parent,call.flags,call.function,call.context,
                       session_,sequence,status,uint32_t(1),uint32_t(0));Raw(w.bytes);
    }
    class Scope final : public CallbackCaptureScope {
        std::shared_ptr<SyncCallbackInputTrace> owner_;
        uint32_t id_;
        bool ended_=false,armed_=false,unobserved_service_=false;
    public:
        Scope(std::shared_ptr<SyncCallbackInputTrace> owner,uint32_t id):owner_(std::move(owner)),id_(id){}
        void Arm()noexcept{armed_=true;Activate();}
        ~Scope() override {if(armed_&&!ended_){Deactivate();owner_->Return(id_,false);}}
        void Returned()noexcept override{if(!ended_){ended_=true;Deactivate();owner_->Return(id_,true,unobserved_service_);}}
        void KernelSignal(const CallbackKernelSignal&r)noexcept override{owner_->Kernel(id_,r);}
        void KernelServiceEntered(uint32_t ordinal)noexcept override{if(ordinal!=222)unobserved_service_=true;}
    };
    void Kernel(uint32_t id,const CallbackKernelSignal&r)noexcept {
        std::lock_guard lock(mutex_);if(!active_)return;
        try{if(stack_.empty()||stack_.back().id!=id||thread_!=std::this_thread::get_id())throw std::runtime_error("Kernel callback ownership changed");if(!kernel_trace_.Record(id,Sequence(),r))FinishLocked(2);}catch(...){FinishLocked(2);}
    }
    void Return(uint32_t id,bool success,bool unobserved_service=false)noexcept {
        std::lock_guard lock(mutex_);
        if(!active_)return;
        try {
            if(stack_.empty()||stack_.back().id!=id||thread_!=std::this_thread::get_id())
                throw std::runtime_error("Callback return ownership/order changed");
            const auto sequence=Sequence();const auto call=stack_.back();
            Event(success?2u:3u,call,sequence,success?1u:0u);stack_.pop_back();
            if(success)++returns_;
            if(!success||unobserved_service)FinishLocked(2);
        }catch(...){FinishLocked(2);}
    }
public:
    static constexpr size_t MaxBytes=1u<<20;
    SyncCallbackInputTrace(std::filesystem::path root,std::shared_ptr<ConsumerInputClock> clock,size_t limit=MaxBytes)
        :root_(std::move(root)),clock_(std::move(clock)),limit_(limit),kernel_trace_(root_) {
        if(!clock_||!root_.is_absolute()||!std::filesystem::is_directory(root_)||std::filesystem::is_symlink(root_)||limit<128||limit>MaxBytes)
            throw std::invalid_argument("Invalid synchronous callback capture directory/budget");
    }
    ~SyncCallbackInputTrace(){Finish(3);}
    void Start(uint32_t session)noexcept {
        std::lock_guard lock(mutex_);
        if(active_||finished_)return;
        try {
            if(!session)throw std::invalid_argument("Callback session missing");
            if(!std::filesystem::create_directory(root_/"sync-callbacks.lock"))throw std::runtime_error("Callback capture already owned");
            locked_=true;
            if(std::filesystem::exists(root_/"sync-callbacks.bin")||std::filesystem::exists(root_/"sync-callbacks.partial"))
                throw std::runtime_error("Preserve existing callback capture");
            file_.open(root_/"sync-callbacks.partial",std::ios::binary|std::ios::out);
            if(!file_)throw std::runtime_error("Cannot open callback capture");
            active_=true;session_=session;
            Writer w(32);const uint8_t magic[]{'T','R','S','C','B','0','0','1'};w.Raw(magic);
            w(uint32_t(2),uint32_t(48),uint64_t(limit_),session,uint32_t(0));Raw(w.bytes);
            if(!kernel_trace_.Start(session))throw std::runtime_error("Callback kernel sidecar unavailable");
        }catch(...){FinishLocked(2);finished_=true;Unlock();}
    }
    std::unique_ptr<CallbackCaptureScope> Begin(uint32_t flags,uint32_t function,uint32_t context)noexcept {
        std::lock_guard lock(mutex_);
        if(!active_)return {};
        try {
            if(flags>1||!function||stack_.size()>=64||calls_>=4096)
                throw std::invalid_argument("Invalid synchronous callback receipt");
            if(thread_!=std::thread::id{}&&thread_!=std::this_thread::get_id())
                throw std::runtime_error("Concurrent callback producer unsupported");
            // Reserve entry plus all outstanding returns and the footer. A full
            // journal cannot leave an apparently complete unmatched callback.
            if(used_+48u*(stack_.size()+3)>limit_){FinishLocked(1);return {};}
            const auto sequence=Sequence();const Call call{calls_+1,stack_.empty()?0u:stack_.back().id,flags,function,context};
            auto scope=std::make_unique<Scope>(shared_from_this(),call.id);
            stack_.push_back(call);thread_=std::this_thread::get_id();++calls_;Event(1,call,sequence,0);scope->Arm();
            return scope;
        }catch(...){FinishLocked(2);return {};}
    }
    void Finish(uint32_t reason=0)noexcept {
        std::lock_guard lock(mutex_);FinishLocked(reason==0&&!stack_.empty()?2u:reason);
    }
};
}
