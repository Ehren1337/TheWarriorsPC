#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace temp_recomp {
enum class SurfaceLockPolicy {Reference,NativeRequired};
inline SurfaceLockPolicy ParseSurfaceLockPolicy(const char*v) {
    if(!v||!*v||!std::strcmp(v,"0")||!std::strcmp(v,"reference"))return SurfaceLockPolicy::Reference;
    if(!std::strcmp(v,"1")||!std::strcmp(v,"required"))return SurfaceLockPolicy::NativeRequired;
    throw std::invalid_argument("Invalid TEMP_RECOMP_NATIVE_SURFACE_LOCK policy");
}
inline SurfaceLockPolicy RuntimeSurfaceLockPolicy() {
    static const auto p=ParseSurfaceLockPolicy(std::getenv("TEMP_RECOMP_NATIVE_SURFACE_LOCK"));return p;
}
} // namespace temp_recomp
