#pragma once

#include <cstdlib>
#include <cstring>

namespace temp_recomp {

inline bool IndexedSharedUploadEnabled() noexcept {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_INDEXED_SHARED_UPLOAD");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}

} // namespace temp_recomp
