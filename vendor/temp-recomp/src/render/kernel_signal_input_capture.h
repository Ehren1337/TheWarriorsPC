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
// Carried forward from the project's bundled runtime/gpu/kernel_signal_input_capture.h.
// Separate bounded kernel-service receipts linked to a synchronous callback journal.
#pragma once
#include "consumer_input_capture.h"
#include "../runtime/core/callback_capture_scope.h"
#include <mutex>
namespace temp_recomp {
class KernelSignalInputTrace {
    using Writer=archive_detail::Writer;
    struct Owner{std::weak_ptr<const void>owner;const void*address;};
    struct Generation{std::weak_ptr<const void>owner;uint32_t value;};
    std::filesystem::path root_;std::ofstream file_;std::mutex mutex_;
    std::vector<Owner>objects_;std::unordered_map<uint64_t,Generation>generations_;
    uint32_t session_=0,events_=0;size_t used_=0;
    bool active_=false,finished_=false,locked_=false,complete_=false;
    static constexpr size_t MaxBytes=1u<<20;
    void Raw(std::span<const uint8_t>bytes){file_.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));if(!file_)throw std::runtime_error("Kernel signal receipt write failed");used_+=bytes.size();}
    void Unlock()noexcept{if(locked_){std::error_code error;std::filesystem::remove(root_/"callback-kernel.lock",error);locked_=false;}}
    void FinishLocked(uint32_t reason)noexcept{
        if(!active_)return;
        try{std::array<uint32_t,24>row{};row[0]=events_+1;row[1]=0xffffffffu;row[2]=events_;row[3]=reason;row[4]=session_;Writer w(96);w(row);Raw(w.bytes);file_.close();if(!file_)throw std::runtime_error("Kernel receipt close failed");active_=false;finished_=true;if(!reason){std::filesystem::rename(root_/"callback-kernel.partial",root_/"callback-kernel.bin");complete_=true;}}
        catch(...){active_=false;finished_=true;file_.close();}Unlock();
    }
public:
    explicit KernelSignalInputTrace(std::filesystem::path root):root_(std::move(root)){}
    ~KernelSignalInputTrace(){Finish(3);}
    bool Start(uint32_t session)noexcept{
        std::lock_guard lock(mutex_);if(active_||finished_)return active_;
        try{if(!session||!std::filesystem::create_directory(root_/"callback-kernel.lock"))throw std::runtime_error("Kernel receipt session/ownership invalid");locked_=true;
            if(std::filesystem::exists(root_/"callback-kernel.bin")||std::filesystem::exists(root_/"callback-kernel.partial"))throw std::runtime_error("Preserve existing kernel receipts");
            file_.open(root_/"callback-kernel.partial",std::ios::binary|std::ios::out);if(!file_)throw std::runtime_error("Cannot open kernel receipts");active_=true;session_=session;
            Writer w(32);const uint8_t magic[]{'T','R','K','S','I','G','0','1'};w.Raw(magic);w(uint32_t(2),uint32_t(96),uint64_t(MaxBytes),session,uint32_t(0));Raw(w.bytes);return true;
        }catch(...){FinishLocked(2);finished_=true;Unlock();return false;}
    }
    bool Record(uint32_t callback,uint32_t sequence,const CallbackKernelSignal&r)noexcept{
        std::lock_guard lock(mutex_);if(!active_)return false;
        try{
            if(!callback||!sequence||sequence&ConsumerInputClock::ExecutingCompletion||r.ordinal!=222)throw std::runtime_error("Invalid callback kernel receipt");
            if(events_>=4096||used_+192>MaxBytes){FinishLocked(1);return false;}
            uint32_t object=0,generation=0;
            if(r.object){
                for(size_t n=0;n<objects_.size();++n)if(objects_[n].address==r.object.get()&&!objects_[n].owner.owner_before(r.object)&&!r.object.owner_before(objects_[n].owner)){object=uint32_t(n+1);break;}
                if(!object){if(objects_.size()>=4096)throw std::length_error("Kernel receipt object cap");objects_.push_back({r.object,r.object.get()});object=uint32_t(objects_.size());}
                const uint64_t key=r.body?(uint64_t(1)<<32)|r.body:r.handle;
                auto found=generations_.find(key);
                if(found==generations_.end()){if(generations_.size()>=4096)throw std::length_error("Kernel receipt generation cap");found=generations_.emplace(key,Generation{r.object,1}).first;}
                else if(found->second.owner.owner_before(r.object)||r.object.owner_before(found->second.owner)){if(found->second.value==UINT32_MAX)throw std::overflow_error("Kernel receipt generation overflow");found->second={r.object,found->second.value+1};}
                generation=found->second.value;
            }
            Writer w(96);w(++events_,callback,session_,sequence,r.ordinal,r.handle,r.count,r.previous_destination,object,generation,r.body,r.kind,uint32_t(r.before),uint32_t(r.after),uint32_t(r.limit),uint32_t(r.previous),r.status,uint32_t(r.completed),uint32_t(r.snapshot),uint32_t(r.after_notification),uint32_t(r.notified),uint32_t(0),uint32_t(0),uint32_t(0));Raw(w.bytes);
            if(!r.completed){FinishLocked(2);return false;}return true;
        }catch(...){FinishLocked(2);return false;}
    }
    bool Finish(uint32_t reason=0)noexcept{std::lock_guard lock(mutex_);FinishLocked(reason);return complete_;}
};
}
