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
// Carried forward from the projectâ€™s bundled runtime/gpu/recorded_state_snapshot.h.
#pragma once
#include "native_graphics_state.h"
#include "../runtime/take_dirty_word.h"
#include <array>
#include <stdexcept>
namespace gpu {
// A synchronous source-state copy with rollback of the marks it took. The
// queue may consume these marks only while their publication epoch is current.
class RecordedStateSnapshot {
    struct Marks {
        const State&source;std::array<uint64_t,State::kDirtyWords>taken{};bool accepted=false;
        explicit Marks(const State&s):source(s){for(size_t i=0;i<taken.size();++i)taken[i]=temp_recomp::TakeDirtyWord(s.dirty.words[i]);}
        ~Marks(){if(!accepted)for(size_t i=0;i<taken.size();++i)source.dirty.words[i].fetch_or(taken[i],std::memory_order_release);}
    } marks_;
    uint64_t epoch_;State state_;
    RecordedStateSnapshot*previous_=nullptr;
    inline static thread_local RecordedStateSnapshot*active_=nullptr;
public:
    RecordedStateSnapshot(const State&source,uint64_t epoch):marks_(source),epoch_(epoch),state_(source){
        // Do not consume marks made during the copy. They also stay on source
        // for the next snapshot,even when this copy observed an earlier value.
        const auto pending=PendingMarks(source);
        for(size_t i=0;i<marks_.taken.size();++i)state_.dirty.words[i].store(marks_.taken[i]|pending[i]|source.dirty.words[i].load(std::memory_order_acquire),std::memory_order_relaxed);
        previous_=active_;active_=this;
    }
    ~RecordedStateSnapshot(){
        if(active_==this)active_=previous_;
        else for(auto*at=active_;at;at=at->previous_)if(at->previous_==this){at->previous_=previous_;break;}
    }
    // A nested source call must see marks held by every unfinished capture.
    // This stack is local to the already-serialized producer,not the renderer.
    static std::array<uint64_t,State::kDirtyWords>PendingMarks(const State&source){
        std::array<uint64_t,State::kDirtyWords>result{};
        for(auto*at=active_;at;at=at->previous_)if(!at->Published()&&at->Source()==&source)
            for(size_t i=0;i<result.size();++i)result[i]|=at->marks_.taken[i];
        return result;
    }
    RecordedStateSnapshot(const RecordedStateSnapshot&)=delete;
    RecordedStateSnapshot&operator=(const RecordedStateSnapshot&)=delete;
    State&Get(){return state_;}const State&Get()const{return state_;}
    // Geometry owns its vertex inputs. Preserve the same dirty-block union
    // across the stream clear, index fields and selected vertex shader.
    void PrepareOwnedGeometryPublication(){
        constexpr size_t streams=offsetof(State,streams), index=offsetof(State,index_buffer);
        constexpr size_t after_index=index+sizeof(uint32_t)*3, shader=offsetof(State,vs);
        static_assert(index==streams+sizeof(State::streams));
        static_assert(after_index<=shader&&shader-after_index<State::kBlock);
        state_.streams={};
        state_.Mark(&state_.streams,shader+sizeof(State::vs)-streams);
    }
    const State*Source()const{return &marks_.source;}
    uint64_t Epoch()const{return epoch_;}
    bool Published()const{return marks_.accepted;}
    void Accept(){if(Published())throw std::invalid_argument("Recorded source snapshot was already published");marks_.accepted=true;}
};
} // namespace gpu
