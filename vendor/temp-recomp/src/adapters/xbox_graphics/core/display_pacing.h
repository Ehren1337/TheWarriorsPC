// Exact developer comparison only; normal play paces at the display boundary.
#pragma once
#include <cstdlib>
#include <cstring>
#include <stdexcept>
// Diagnostic reference keeps the former fixed sleep for matched comparisons.
inline bool NativeVBlankEvents(){
    static const bool enabled=[]{
        const char* v=std::getenv("TEMP_RECOMP_VBLANK_WAIT");
        if(v&&(!std::strcmp(v,"reference")||!std::strcmp(v,"0")))return false;
        if(!v||!std::strcmp(v,"event")||!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("Invalid TEMP_RECOMP_VBLANK_WAIT policy");
    }();return enabled;
}
inline bool NativeDisplayPacing(){
    static const bool enabled=[]{const char*v=std::getenv("TEMP_RECOMP_DISPLAY_PACING");return !v||std::strcmp(v,"reference")!=0;}();
    return enabled;
}
