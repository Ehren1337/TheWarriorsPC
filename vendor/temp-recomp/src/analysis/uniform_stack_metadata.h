// Separate admission metadata. This never edits a caller or installs a hook.
#pragma once
#include "uniform_stack_calls.h"
#include <sstream>
namespace temp_recomp {
inline std::string UniformStackMetadata(const std::vector<UniformStackCall>&sites,uint32_t writer=0) {
    std::ostringstream out;
    out<<"#pragma once\n#include <array>\n#include <cstdint>\n"
       <<"// Argument facts only;runtime ownership,DF and address domains still require admission.\n"
       <<"struct ImageNativeStackUniformSite {uint32_t caller,call,first,words,source_delta,return_pc;};\n"
       <<"#define IMAGE_NATIVE_STACK_UNIFORM_WRITER "<<writer<<"u\n"
       <<"inline constexpr std::array<ImageNativeStackUniformSite,"<<sites.size()<<"> image_native_stack_uniform_sites = {{\n";
    for(const auto&s:sites)out<<"    {"<<s.caller<<"u,"<<s.call<<"u,"<<s.first<<"u,"<<s.words<<"u,"<<s.source_from_callee_stack<<"u,"<<s.return_pc<<"u},\n";
    out<<"}};\n";
    return out.str();
}
// Every proved stack source belongs to this checked runtime-selected path.
// Unknown argument facts remain optional; literal sites retain their exact facts.
inline std::string UniformStackSourceMetadata(const std::vector<UniformStackSourceCall>&sites,uint32_t writer=0) {
    std::ostringstream out;const size_t count=sites.size();
    out<<"#pragma once\n#include <array>\n#include <cstdint>\n#include <optional>\n"
       <<"struct ImageNativeStackSourceSite {uint32_t caller,call,source_delta,return_pc;std::optional<uint32_t> first,words;};\n"
       <<"#define IMAGE_NATIVE_STACK_SOURCE_WRITER "<<writer<<"u\n"
       <<"inline constexpr std::array<ImageNativeStackSourceSite,"<<count<<"> image_native_stack_source_sites = {{\n";
    auto fact=[&](const std::optional<uint32_t>&v){if(v)out<<*v<<"u";else out<<"std::nullopt";};
    for(const auto&s:sites){
        out<<"    {"<<s.caller<<"u,"<<s.call<<"u,"<<s.source_from_callee_stack<<"u,"<<s.return_pc<<"u,";
        fact(s.first);out<<",";fact(s.words);out<<"},\n";
    }
    out<<"}};\n";return out.str();
}
} // namespace temp_recomp
