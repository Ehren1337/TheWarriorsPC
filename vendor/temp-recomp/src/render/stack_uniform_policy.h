#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <memory>
#include "inline_constant_control.h"
namespace temp_recomp {
inline bool InitialUniformRecordsEnabled() {
    static const bool enabled=[] {
        const char*value=std::getenv("TEMP_RECOMP_NATIVE_UNIFORM_RECORDS");
        if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return false;
        if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return true;
        throw std::invalid_argument("Native uniform records accepts reference/0 or required/1");
    }();return enabled;
}
// Optional comparison only. Normal play allocates nothing and opens no file.
inline InlineConstantControl* UniformRecordComparisonControl(){
    static const auto control=[]()->std::unique_ptr<InlineConstantControl>{
        const char*path=std::getenv("TEMP_RECOMP_NATIVE_UNIFORM_CONTROL");
        if(!path||!*path)return {};
        return std::make_unique<InlineConstantControl>(InitialUniformRecordsEnabled()?InlineConstantPolicy::NativeRequired:InlineConstantPolicy::Reference,std::filesystem::path(path));
    }();return control.get();
}
inline bool UniformRecordsEnabled(){
    if(auto*control=UniformRecordComparisonControl())return control->Current()==InlineConstantPolicy::NativeRequired;
    return InitialUniformRecordsEnabled();
}
inline bool InitialStackUniformsEnabled() {
    static const bool enabled=[] {
        const char*value=std::getenv("TEMP_RECOMP_NATIVE_STACK_UNIFORMS");
        if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return false;
        if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return true;
        throw std::invalid_argument("Native stack uniforms accepts reference/0 or required/1");
    }();
    return enabled;
}
// Explicit same-process comparison, polled only after pending work drains.
// Unset control path allocates no object and performs no file I/O.
inline InlineConstantControl* StackUniformComparisonControl(){
    static const auto control=[]()->std::unique_ptr<InlineConstantControl>{
        const char*path=std::getenv("TEMP_RECOMP_NATIVE_STACK_UNIFORM_CONTROL");
        if(!path||!*path)return {};
        return std::make_unique<InlineConstantControl>(InitialStackUniformsEnabled()?InlineConstantPolicy::NativeRequired:InlineConstantPolicy::Reference,std::filesystem::path(path));
    }();return control.get();
}
inline bool StackUniformsEnabled(){
    if(auto*control=StackUniformComparisonControl())return control->Current()==InlineConstantPolicy::NativeRequired;
    return InitialStackUniformsEnabled();
}
} // namespace temp_recomp
