// Native attribute selection is explicit. Unsupported native calls never run
// the original packet writer. Reference is reserved for controlled comparison.
#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace temp_recomp {
enum class VertexAttributePolicy { Reference, NativeRequired };
inline VertexAttributePolicy ParseVertexAttributePolicy(const char* value) {
    if(!value || !*value || !std::strcmp(value,"0") || !std::strcmp(value,"reference"))
        return VertexAttributePolicy::Reference;
    if(!std::strcmp(value,"1") || !std::strcmp(value,"required"))
        return VertexAttributePolicy::NativeRequired;
    throw std::invalid_argument("Invalid TEMP_RECOMP_NATIVE_VERTEX_ATTRIBUTES policy");
}
inline VertexAttributePolicy RuntimeVertexAttributePolicy() {
    static const auto policy=ParseVertexAttributePolicy(std::getenv("TEMP_RECOMP_NATIVE_VERTEX_ATTRIBUTES"));
    return policy;
}
} // namespace temp_recomp
