// Optional diagnostic selector. Caller owns the completed-frame boundary;
// rejected native configuration never changes the published selection.
#pragma once
#include "inline_constant_control.h"
namespace temp_recomp {
class NativePreparationControl {
    InlineConstantControl selection_;
public:
    explicit NativePreparationControl(bool native,std::filesystem::path path={}):
        selection_(native?InlineConstantPolicy::NativeRequired:InlineConstantPolicy::Reference,std::move(path)){}
    bool Enabled()const{return selection_.Enabled();}
    bool Native()const{return selection_.Current()==InlineConstantPolicy::NativeRequired;}
    template<class Validate>std::optional<bool>Poll(bool idle,Validate&&validate,bool force=false){
        if(!idle)return {};
        const auto changed=selection_.PollChecked([&](InlineConstantPolicy policy){validate(policy==InlineConstantPolicy::NativeRequired);},force);
        if(!changed)return {};return *changed==InlineConstantPolicy::NativeRequired;
    }
};
} // namespace temp_recomp
