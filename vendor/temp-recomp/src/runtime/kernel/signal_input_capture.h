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
// Capture-only staging: copying counts under the existing dispatcher lock adds
// no file I/O or journal lock there. Publish only after the kernel call unwinds.
#pragma once
#include "../core/callback_capture_scope.h"
namespace temp_recomp {
class KernelSignalCapture {
    inline static thread_local KernelSignalCapture*current_=nullptr;
    KernelSignalCapture*previous_=nullptr;
    CallbackCaptureScope*callback_=nullptr;
    CallbackKernelSignal record_;
public:
    KernelSignalCapture(uint32_t ordinal,uint32_t handle,uint32_t count,uint32_t destination)noexcept
        :callback_(CallbackCaptureScope::Current()){
        if(callback_){record_.ordinal=ordinal;record_.handle=handle;record_.count=count;record_.previous_destination=destination;previous_=current_;current_=this;}
    }
    ~KernelSignalCapture(){if(callback_){current_=previous_;callback_->KernelSignal(record_);}}
    void Object(std::shared_ptr<const void>owner,uint32_t body,uint32_t kind,uint32_t validation_status)noexcept{
        if(callback_){record_.object=std::move(owner);record_.body=body;record_.kind=kind;record_.status=validation_status;record_.completed=validation_status!=0;}
    }
    void Result(int32_t previous,uint32_t status)noexcept{if(callback_){record_.previous=previous;record_.status=status;}}
    void Finish()noexcept{if(callback_)record_.completed=true;}
    static void Before(int32_t before,int32_t limit)noexcept{if(current_){auto&r=current_->record_;r.before=before;r.after=before;r.after_notification=before;r.limit=limit;r.snapshot=true;}}
    static void After(int32_t after)noexcept{if(current_)current_->record_.after=after;}
    static void AfterNotification(int32_t after)noexcept{if(current_){current_->record_.after_notification=after;current_->record_.notified=true;}}
    KernelSignalCapture(const KernelSignalCapture&)=delete;
    KernelSignalCapture&operator=(const KernelSignalCapture&)=delete;
};
}
