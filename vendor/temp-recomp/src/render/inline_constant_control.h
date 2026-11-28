// Optional diagnostic comparison, not a graphics fallback or game-specific hook.
#pragma once
#include "inline_constant_policy.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace temp_recomp {
inline const char* InlineConstantPolicyName(InlineConstantPolicy policy) {
    return policy==InlineConstantPolicy::Native24Required?"native24":
           policy==InlineConstantPolicy::NativeRequired?"required":
           policy==InlineConstantPolicy::NativeAll?"all":
           policy==InlineConstantPolicy::NativeLarge?"auto":"reference";
}
class InlineConstantControl {
    using Clock=std::chrono::steady_clock;
    const InlineConstantPolicy initial_;
    std::atomic<InlineConstantPolicy> current_;
    std::filesystem::path path_;
    Clock::time_point checked_{};
public:
    InlineConstantControl(InlineConstantPolicy initial,std::filesystem::path path={}):
        initial_(initial),current_(initial),path_(std::move(path)) {
        if(!path_.empty()) {
            if(initial==InlineConstantPolicy::Native24Required)
                throw std::invalid_argument("Native24 fixed selection cannot use a comparison control file");
            if(!path_.is_absolute()||!std::filesystem::is_regular_file(path_))
                throw std::invalid_argument("Native constant comparison requires an existing absolute control file");
            Poll(true);
        }
    }
    bool Enabled() const { return !path_.empty(); }
    InlineConstantPolicy Current() const {
        return Enabled()?current_.load(std::memory_order_relaxed):initial_;
    }
    // Caller drains old source work and serializes producer state first. The
    // optional control chooses explicit experiments; it never responds to a
    // failed native admission by enabling the original writer.
    template<class Validate>std::optional<InlineConstantPolicy> PollChecked(Validate&&validate,bool force=false) {
        if(!Enabled())return {};
        const auto now=Clock::now();
        if(!force&&now-checked_<std::chrono::milliseconds(100))return {};
        checked_=now;
        std::ifstream input(path_,std::ios::binary);
        if(!input)throw std::runtime_error("Native constant comparison file is unavailable");
        std::array<char,33> bytes{};input.read(bytes.data(),bytes.size());
        const auto n=static_cast<size_t>(input.gcount());
        if(input.bad()||n>32)throw std::runtime_error("Invalid native constant comparison file size");
        std::string_view text(bytes.data(),n);
        while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'))text.remove_suffix(1);
        InlineConstantPolicy selected;
        if(text=="reference")selected=InlineConstantPolicy::Reference;
        else if(text=="required")selected=InlineConstantPolicy::NativeRequired;
        else throw std::runtime_error("Native constant comparison accepts only reference or required");
        if(selected==current_.load(std::memory_order_relaxed))return {};
        validate(selected); // Rejected requests must not publish a new selection.
        current_.store(selected,std::memory_order_relaxed);return selected;
    }
    std::optional<InlineConstantPolicy> Poll(bool force=false){return PollChecked([](InlineConstantPolicy){},force);}
};
inline InlineConstantControl& RuntimeInlineConstantControl() {
    static InlineConstantControl control(
        ParseInlineConstantPolicy(std::getenv("TEMP_RECOMP_INLINE_CONSTANTS")),
        []{const char* path=std::getenv("TEMP_RECOMP_INLINE_CONSTANT_CONTROL");
           return path&&*path?std::filesystem::path(path):std::filesystem::path{};}());
    return control;
}
}
