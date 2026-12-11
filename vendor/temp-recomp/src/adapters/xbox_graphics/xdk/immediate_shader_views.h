#pragma once
#include "gpu/state.h"
#include "primitive_register_capture.h"
#include "register_capture.h"
#include <array>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <utility>
namespace xdk {
// Serialized by the device lock. Cache retirement drops only cache ownership;
// selected/queued views keep their immutable program/layout independently.
class ImmediateShaderViews {
    struct AlwaysRetain {bool operator()()const noexcept{return true;}};
    using Key=std::tuple<gpu::VertexShader*,uint32_t,uint16_t,bool>;
    struct Entry {
        std::weak_ptr<gpu::VertexShader> source;
        std::shared_ptr<gpu::VertexShader> view;
    };
    std::map<Key,Entry>entries_;
    using LayoutKey = std::tuple<uint16_t, uint16_t, bool>;
    struct LayoutEntry {
        LayoutKey key;
        std::shared_ptr<const gpu::VertexLayout> layout;
    };
    // Immediate layouts describe register rows independently of the selected
    // shader program. Only the last few distinct row shapes need cache owners.
    std::array<LayoutEntry, 8> layouts_{};
    size_t next_layout_ = 0;
    // Composed sources can change on every upload without a handle deletion.
    // Sweep on insertions so their weak entries cannot accumulate indefinitely.
    static constexpr unsigned SweepInterval = 32;
    unsigned insertions_ = 0;
public:
    // Build must leave shader view entries alone. Return shared ownership by value:
    // a later reentrant delete/reset during submission cannot invalidate it.
    template<class Build,class CanRetain=AlwaysRetain>std::shared_ptr<gpu::VertexShader>Get(
        const std::shared_ptr<gpu::VertexShader>&source,uint32_t mask,
        uint16_t stored,bool pretransformed,Build&&build,CanRetain can_retain={}){
        const Key key{source.get(),mask,stored,pretransformed};
        if(auto found=entries_.find(key);found!=entries_.end()){
            if(!source || !found->second.source.expired())return found->second.view;
            // A separately allocated source can reuse an expired address.
            entries_.erase(found);
        }
        auto view=build();if(!view)throw std::invalid_argument("Immediate view factory returned no shader");
        // Only misses need lifecycle admission. Retired selected sources still
        // draw natively,but must not reacquire persistent cache ownership.
        if(!can_retain())return view;
        if(++insertions_ == SweepInterval){
            insertions_ = 0;
            std::erase_if(entries_, [](const auto& item) {
                return std::get<0>(item.first) && item.second.source.expired();
            });
        }
        return entries_.emplace(key,Entry{source,std::move(view)}).first->second.view;
    }
    std::pair<std::shared_ptr<const gpu::VertexLayout>, bool> NativeLayout(
        uint16_t active, const temp_recomp::PrimitiveRegisterCapture& capture,
        bool pretransformed, bool reuse) {
        const LayoutKey key{active, capture.StoredMask(), pretransformed};
        if (reuse) {
            for (const auto& entry : layouts_)
                if (entry.layout && entry.key == key) return {entry.layout, false};
        }
        auto description = capture.Active() ? capture.Layout(active) : temp_recomp::PackedFloat4VertexLayout(active);
        description.pretransformed = pretransformed;
        auto layout = gpu::CreateVertexLayout(description);
        if (reuse) {
            layouts_[next_layout_] = {key, layout};
            next_layout_ = (next_layout_ + 1) % layouts_.size();
        }
        return {std::move(layout), true};
    }
    void EraseHandle(uint32_t handle)noexcept{
        std::erase_if(entries_, [handle](const auto& item) {
            if(!std::get<0>(item.first))return false;
            const auto source = item.second.source.lock();
            return !source || source->handle == handle;
        });
    }
    void Clear() noexcept {
        entries_.clear();
        insertions_ = 0;
        layouts_ = {};
        next_layout_ = 0;
    }
    size_t Size()const noexcept{return entries_.size();}
};
} // namespace xdk
