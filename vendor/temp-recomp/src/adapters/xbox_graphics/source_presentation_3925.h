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
// Carried forward from runtime/xdk/source_presentation_3925.h, added in 79cf58f.
#pragma once
#include "../../render/source_presentation_queue.h"
#include "presentation_record_3925.h"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>
namespace xdk {
using SourceFlip3925 = temp_recomp::SourcePresentationFlip;
using SourcePresentation3925 = temp_recomp::SourcePresentationQueue;
struct SourcePresentationPacket3925 {SourceFlip3925 flip;uint32_t words=0;};
inline std::optional<SourcePresentationPacket3925> ReadSourcePresentation3925(std::span<const uint32_t>words){
    unsigned first=0;
    if(words.empty())return {};
    if(words[0]==0x4012c){
        if(words.size()<10||words[1]||words[2]!=0x40100||words[3]||words[4]!=0x40110||words[5])return {};
        first=6;
    }else if(words[0]==0x40110){
        if(words.size()<6||words[1])return {};
        first=2;
    }
    if(words.size()<first+4||words[first]!=0x41d8c||words[first+2]!=0x40100)return {};
    const auto kind=words[first+3];if(kind!=0x300&&kind!=0x304)return {};
    unsigned length=first+4;
    if(words.size()>=length+2&&words[length]==0x40130&&words[length+1]==0)length+=2;
    // GPU idle and flip-read/write interlocks are replaced together by the
    // actual-GPU completion boundary and its display/publication acknowledgement.
    return SourcePresentationPacket3925{{kind,words[first+1]},length};
}
// Stage the reviewed CPU updates. Commit only after the native presentation
// request returns successfully; no allocator lease may span that request.
class SourcePresentationPlan3925 {
    struct WriteRecord {uint32_t offset,before,after;};
    std::array<WriteRecord,4>writes_{};
    unsigned count_=0;
public:
    uint32_t physical=0,gamma_offset=0;
    bool selected=false;
    std::optional<std::array<uint8_t,768>>gamma;
    template<class Memory>struct IO {
        SourcePresentationPlan3925&plan;Memory&memory;
        uint32_t Read(uint32_t at){
            for(unsigned i=0;i<plan.count_;++i)if(plan.writes_[i].offset==at)return plan.writes_[i].after;
            return memory.Read(at);
        }
        void Write(uint32_t at,uint32_t value){
            for(unsigned i=0;i<plan.count_;++i)if(plan.writes_[i].offset==at){plan.writes_[i].after=value;return;}
            if(plan.count_==plan.writes_.size())throw std::logic_error("Older presentation publication overflow");
            plan.writes_[plan.count_++]={at,memory.Read(at),value};
        }
        void Flip(uint32_t at){if(plan.selected)throw std::logic_error("Multiple older source flips");plan.selected=true;plan.physical=at;}
        void Gamma(uint32_t at){plan.gamma.emplace();plan.gamma_offset=at;memory.Copy(at,*plan.gamma);}
    };
    template<class Memory>void Prepare(Memory&memory,SourceFlip3925 request){
        if(count_||selected)throw std::logic_error("Older presentation plan reused");
        IO<Memory>io{*this,memory};
        if(request.kind==0x300)ConsumeImmediateFlip3925(io,request.physical);
        else if(request.kind==0x304){
            // Eligibility was reserved by the native field service before
            // this transaction, rather than guessed from a CPU blank counter.
            if(!ConsumeQueuedFlip3925(io,true))throw std::logic_error("Older source flip lost its queued record");
        }else throw std::invalid_argument("Invalid older presentation plan method");
        if(!selected||physical!=request.physical)throw std::logic_error("Older source framebuffer selection changed");
    }
    template<class Memory>void Commit(Memory&memory){
        if(!selected)throw std::logic_error("Unprepared older presentation plan");
        for(unsigned i=0;i<count_;++i)if(memory.Read(writes_[i].offset)!=writes_[i].before)
            throw std::logic_error("Older presentation CPU publication changed while displaying");
        bool same_gamma=true;
        if(gamma){std::array<uint8_t,768>current;memory.Copy(gamma_offset,current);same_gamma=current==*gamma;}
        for(unsigned i=0;i<count_;++i){
            const auto&w=writes_[i];
            // A newly published CPU ramp belongs to a subsequent display.
            if(!same_gamma&&(w.offset==PresentationLayout3925::pending||w.offset==PresentationLayout3925::pending+4))continue;
            memory.Write(w.offset,w.after);
        }
        selected=false;
    }
};

template<class Host>
uint32_t AdmitSourcePresentation3925(uint32_t at, uint32_t end, bool draw_ready, Host& host) {
    if (end < at || end - at < 16) return 0;
    std::array<uint32_t, 12> words{};
    const auto count = std::min<size_t>((end - at) / sizeof(uint32_t), words.size());
    const auto packet_words = std::span(words).first(count);
    host.ReadPacket(at, packet_words);
    const auto packet = ReadSourcePresentation3925(packet_words);
    if (!packet) return 0;
    if (!draw_ready || !host.HasBackend())
        throw std::invalid_argument("Older flip inside an incomplete draw");

    // Late guest calls still unwind when shutdown has cleared the owner.
    const auto state = SourcePresentation3925::RequireOwner(host.CurrentOwner());
    host.RequireFramebuffer(packet->flip.physical);
    host.SyncDeferredState();
    state->Insert(packet->flip, [&](temp_recomp::CompletionMarker marker) {
        host.QueueBoundary(std::move(marker));
    });
    return packet->words;
}

// Access grants a bounded guest view for each CPU operation. Its lease ends
// before display or field acknowledgement, both of which can wait.
template<class Access, class Present>
void DeliverSourcePresentation3925(SourceFlip3925 flip, temp_recomp::CompletionMarker marker,
                                   SourcePresentation3925& owner, Access&& access, Present&& present) {
    uint64_t field = 0;
    if (flip.kind == 0x304) {
        field = owner.WaitField([&] {
            return access([&](auto& memory) {
                QueueFlip3925(memory, flip.physical);
                return memory.Read(PresentationLayout3925::interval);
            });
        });
    }

    SourcePresentationPlan3925 plan;
    access([&](auto& memory) { plan.Prepare(memory, flip); });
    const auto gamma = plan.gamma ? std::span<const uint8_t>(*plan.gamma) : std::span<const uint8_t>{};
    present(plan.physical, std::move(marker), gamma);
    if (owner.Closed()) throw SourcePresentation3925::Canceled{};
    access([&](auto& memory) { plan.Commit(memory); });
    if (field) owner.FinishField(field);
}


} // namespace xdk
