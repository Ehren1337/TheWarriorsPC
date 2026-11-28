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
// Capture-build-only CPU callback receipt. Never included by ordinary builds.
#pragma once
#include <cstdint>
#include <memory>
namespace temp_recomp {
struct CallbackKernelSignal {
    uint32_t ordinal=0,handle=0,count=0,previous_destination=0;
    uint32_t body=0,kind=0xffffffffu,status=0;
    int32_t before=0,after=0,limit=0,previous=0,after_notification=0;
    bool completed=false,snapshot=false,notified=false;
    std::shared_ptr<const void>object;
};
class CallbackCaptureScope {
    inline static thread_local CallbackCaptureScope*current_=nullptr;
    CallbackCaptureScope*previous_=nullptr;
    bool active_=false;
protected:
    void Activate()noexcept{previous_=current_;current_=this;active_=true;}
    void Deactivate()noexcept{
        if(!active_)return;
        if(current_==this)current_=previous_;
        else for(auto*scope=current_;scope;scope=scope->previous_)if(scope->previous_==this){scope->previous_=previous_;break;}
        active_=false;
    }
public:
    CallbackCaptureScope()=default;
    CallbackCaptureScope(const CallbackCaptureScope&)=delete;
    CallbackCaptureScope&operator=(const CallbackCaptureScope&)=delete;
    virtual ~CallbackCaptureScope(){Deactivate();}
    static CallbackCaptureScope*Current()noexcept{return current_;}
    virtual void Returned() noexcept = 0;
    virtual void KernelSignal(const CallbackKernelSignal&)noexcept=0;
    // Called at the recompiled kernel dispatch boundary. Recorders may reject
    // unobserved services; entry notification itself must not do I/O or lock.
    virtual void KernelServiceEntered(uint32_t)noexcept {}
};
}
