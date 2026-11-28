// Unsupported native links stop explicitly. Original linking is selected only
// by the reference comparison policy; it is never an error fallback.
#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace temp_recomp {
enum class VertexLinkPolicy {Reference,NativeRequired};
inline VertexLinkPolicy ParseVertexLinkPolicy(const char* value){
    if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return VertexLinkPolicy::Reference;
    if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return VertexLinkPolicy::NativeRequired;
    throw std::invalid_argument("Invalid TEMP_RECOMP_NATIVE_VERTEX_LINK policy");
}
inline VertexLinkPolicy RuntimeVertexLinkPolicy(){
    static const auto policy=ParseVertexLinkPolicy(std::getenv("TEMP_RECOMP_NATIVE_VERTEX_LINK"));return policy;
}
} // namespace temp_recomp
