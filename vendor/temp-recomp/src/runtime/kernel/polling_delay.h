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

// Runtime bridge for automatically recognized producer/consumer polling pairs.
// The original Sleep wrappers execute unchanged, including guest stack writes.
#pragma once
#include "../../render/polling_word.h"
#include "../core/profile.h"
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace kernel {
inline bool PollingNotificationsEnabled() {
    static const bool enabled=[] {
        const char* raw=std::getenv("TEMP_RECOMP_POLLING_NOTIFY");
        const std::string_view value=raw?raw:"";
        if(value.empty()||value=="0"||value=="reference")return false;
        if(value=="1"||value=="required")return true;
        throw std::invalid_argument("Invalid TEMP_RECOMP_POLLING_NOTIFY policy");
    }();
    return enabled;
}
class PollingDelayScope;
inline thread_local PollingDelayScope* current_polling_delay=nullptr;
class PollingDelayScope {
public:
    PollingDelayScope(temp_recomp::PollingWord& progress,const void* word,uint32_t expected)
        :progress_(progress),word_(word),expected_(expected),previous_(current_polling_delay),enabled_(PollingNotificationsEnabled()) {
        if(enabled_)current_polling_delay=this;
    }
    ~PollingDelayScope(){if(enabled_)current_polling_delay=previous_;}
    PollingDelayScope(const PollingDelayScope&)=delete;
    PollingDelayScope& operator=(const PollingDelayScope&)=delete;
    bool WaitUntil(std::chrono::steady_clock::time_point deadline) {
        return progress_.WaitUntil(word_,expected_,deadline);
    }
private:
    temp_recomp::PollingWord& progress_;
    const void* word_;
    uint32_t expected_;
    PollingDelayScope* previous_;
    bool enabled_;
};
inline void PublishPollingCursor(temp_recomp::PollingWord& progress,void* word,uint32_t value) {
    if(PollingNotificationsEnabled())progress.Publish(word,value);
    else std::memcpy(word,&value,sizeof(value)); // Explicit original comparison.
}
inline bool TryPollingDelay(int64_t interval,bool alertable,int64_t deadline_ns) {
    auto* scope=current_polling_delay;
    if(!scope)return false;
    if(interval!=-100000||alertable)
        throw std::runtime_error("Recognized polling delay violated original nonalertable10ms contract");
    TEMP_XBE_ZONE("Native polling cursor wait");
    const bool progressed=scope->WaitUntil(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)));
#ifdef TEMP_RECOMP_TRACY
    ZoneValue(progressed?1:0);
#endif
    return true;
}
} // namespace kernel
