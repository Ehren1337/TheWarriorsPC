#pragma once

// Moved from the bundled runtime/xdk/source_publication.h without changing its types or behavior.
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

#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>
namespace xdk {
// CPU visibility of source data is distinct from native GPU completion.
// A fence may acknowledge only the publication prefix it actually depends on.
class SourcePublicationProgress {
    static constexpr uint64_t failed=uint64_t(1)<<63;
    std::atomic<uint64_t>state_{0};
public:
    static void Validate(uint64_t prefix){if(!prefix||prefix>=failed)throw std::invalid_argument("Invalid source publication prefix");}
    void Complete(uint64_t prefix){
        Validate(prefix);auto prior=state_.load(std::memory_order_acquire);
        for(;;){
            if(prior&failed)throw std::runtime_error("Native source publication failed");
            if(prefix<prior)throw std::logic_error("Source publication moved backwards");
            if(prefix==prior)return;
            if(state_.compare_exchange_weak(prior,prefix,std::memory_order_acq_rel,std::memory_order_acquire))break;
        }
        state_.notify_all();
    }
    void Fail()noexcept{state_.fetch_or(failed,std::memory_order_release);state_.notify_all();}
    // One acquire snapshot for bounded source-only routing. Failed domains
    // cannot authorize future words,even if an older prefix had completed.
    uint64_t CompletedPrefix()const{
        const auto value=state_.load(std::memory_order_acquire);
        if(value&failed)throw std::runtime_error("Native source publication failed");
        return value;
    }
    bool Ready(uint64_t prefix)const{
        Validate(prefix);const auto value=state_.load(std::memory_order_acquire);
        if((value&~failed)>=prefix)return true;
        if(value&failed)throw std::runtime_error("Native source publication failed");
        return false;
    }
    void Wait(uint64_t prefix)const{
        for(;;){const auto value=state_.load(std::memory_order_acquire);
            if((value&~failed)>=prefix){Validate(prefix);return;}
            Validate(prefix);if(value&failed)throw std::runtime_error("Native source publication failed");
            state_.wait(value,std::memory_order_acquire);
        }
    }
};
struct SourcePublicationDependency {
    std::shared_ptr<SourcePublicationProgress>progress;
    uint64_t prefix=0;
    void Validate()const{if(progress)SourcePublicationProgress::Validate(prefix);else if(prefix)throw std::invalid_argument("Source publication owner missing");}
    bool Ready()const{Validate();return !progress||progress->Ready(prefix);}
    void Wait()const{Validate();if(progress)progress->Wait(prefix);}
};
}
