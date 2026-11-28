/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from the project's bundled runtime/gpu/native_vertex_fetch.h.
#pragma once

#include "vertex_assembly.h"
#include "native_geometry/vertex_fetch.h"

#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {

inline bool PackedVertexRowsEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_PACKED_VERTEX_ROWS");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_PACKED_VERTEX_ROWS must be0or1");}();return enabled;
}

inline bool NativeVertexFetchEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_VERTEX_FETCH");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_VERTEX_FETCH must be0or1");}();return enabled;
}

} // namespace temp_recomp
