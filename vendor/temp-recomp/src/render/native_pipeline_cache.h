#pragma once

namespace temp_recomp {

// A captured pipeline retains exactly one source key and its native state.
// Each SDK adapter translates its own raw state before using this cache.
template<class Key, class State>
class NativePipelineCache {
    Key key_{};
    State prepared_{};
    bool valid_ = false;

public:
    template<class Decode>
    bool Refresh(const Key& key, Decode decode) {
        if (valid_ && key == key_) return false;
        prepared_ = decode(key);
        key_ = key;
        valid_ = true;
        return true;
    }

    const State& Prepared() const noexcept { return prepared_; }
};

} // namespace temp_recomp
