// Reference is an explicit comparison choice. A rejected native request never
// invokes the original Xbox resource-access function.
#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace temp_recomp {
enum class ResourceAccessPolicy {Reference,NativeRequired};
inline ResourceAccessPolicy ParseResourceAccessPolicy(const char* value){
    if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return ResourceAccessPolicy::Reference;
    if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return ResourceAccessPolicy::NativeRequired;
    throw std::invalid_argument("Invalid TEMP_RECOMP_NATIVE_RESOURCE_ACCESS policy");
}
inline ResourceAccessPolicy RuntimeResourceAccessPolicy(){
    static const auto policy=ParseResourceAccessPolicy(std::getenv("TEMP_RECOMP_NATIVE_RESOURCE_ACCESS"));return policy;
}
} // namespace temp_recomp
