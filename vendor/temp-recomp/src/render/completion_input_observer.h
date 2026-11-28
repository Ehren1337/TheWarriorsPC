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
// Carried forward from the project's bundled runtime/gpu/completion_input_observer.h.
// Owned completion receipt;forwards the original sink without dispatching work.
#pragma once
#include "native_completion.h"
#include <atomic>
namespace temp_recomp {
class CompletionInputObserver final:public CompletionSink{
 std::shared_ptr<CompletionSink>original_;std::atomic<uint32_t>calls_{0},result_{0};
public:
 struct Receipt{uint32_t status=0;bool accepted=false;}; // 0pending,1ready,2failed,3duplicate
 explicit CompletionInputObserver(std::shared_ptr<CompletionSink>sink):original_(std::move(sink)){if(!original_)throw std::invalid_argument("Missing completion observer sink");}
 bool Complete(uint64_t ticket,bool success)noexcept override{const bool accepted=original_->Complete(ticket,success);result_.store((success?1u:2u)|(accepted?4u:0u),std::memory_order_release);calls_.fetch_add(1,std::memory_order_release);return accepted;}
 Receipt Read()const noexcept{const auto count=calls_.load(std::memory_order_acquire);if(count!=1)return {count?3u:0u,false};const auto value=result_.load(std::memory_order_acquire);return {value&3u,bool(value&4u)};}
 bool SupportsAcknowledgement()const noexcept override{return original_->SupportsAcknowledgement();}
 bool Closed()const override{return original_->Closed();}
 bool SupportsAcknowledgementPolling()const noexcept override{return original_->SupportsAcknowledgementPolling();}
 std::optional<bool>PollAcknowledged(uint64_t ticket)const override{return original_->PollAcknowledged(ticket);}
 bool DeliveryInProgress(uint64_t ticket)const override{return original_->DeliveryInProgress(ticket);}
 bool SupportsAcknowledgementService()const noexcept override{return original_->SupportsAcknowledgementService();}
 void WakeAcknowledgementService()override{original_->WakeAcknowledgementService();}
 bool WaitAcknowledgedServiced(uint64_t ticket,const std::function<void()>&service)override{return original_->WaitAcknowledgedServiced(ticket,service);}
 bool WaitAcknowledged(uint64_t ticket)override{return original_->WaitAcknowledged(ticket);}
};
} // namespace temp_recomp
