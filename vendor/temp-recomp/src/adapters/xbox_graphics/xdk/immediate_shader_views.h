#pragma once
#include "gpu/state.h"
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>
namespace xdk {
// Serialized by the device lock. Cache retirement drops only cache ownership;
// selected/queued views keep their immutable program/layout independently.
class ImmediateShaderViews {
    struct AlwaysRetain {bool operator()()const noexcept{return true;}};
    using Key=std::tuple<gpu::VertexShader*,uint32_t,uint16_t,bool>;
    struct Entry {std::shared_ptr<gpu::VertexShader>source,view;};
    std::map<Key,Entry>entries_;
public:
    // Build must not reenter/mutate this cache. Return shared ownership by value:
    // a later reentrant delete/reset during submission cannot invalidate it.
    template<class Build,class CanRetain=AlwaysRetain>std::shared_ptr<gpu::VertexShader>Get(
        const std::shared_ptr<gpu::VertexShader>&source,uint32_t mask,
        uint16_t stored,bool pretransformed,Build&&build,CanRetain can_retain={}){
        const Key key{source.get(),mask,stored,pretransformed};
        if(auto found=entries_.find(key);found!=entries_.end())return found->second.view;
        auto view=build();if(!view)throw std::invalid_argument("Immediate view factory returned no shader");
        // Only misses need lifecycle admission. Retired selected sources still
        // draw natively,but must not reacquire persistent cache ownership.
        if(!can_retain())return view;
        return entries_.emplace(key,Entry{source,std::move(view)}).first->second.view;
    }
    void EraseHandle(uint32_t handle)noexcept{
        for(auto it=entries_.begin();it!=entries_.end();)
            if(it->second.source&&it->second.source->handle==handle)it=entries_.erase(it);else ++it;
    }
    void Clear()noexcept{entries_.clear();}
    size_t Size()const noexcept{return entries_.size();}
};
} // namespace xdk
