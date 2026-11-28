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
#pragma once
#include <cstdlib>
#include <cstring>

namespace kernel {
// Optional native-host policy. Keep XMountUtilityDrive's successful ABI: some
// titles treat a failed mount as a boot error. Instead make this SDK's utility
// cache device unavailable to file operations, allowing the title's own source
// fallback. Other games must validate that fallback before enabling this flag.
// The process-start policy is latched; changing it with open handles is unsupported.
inline bool UtilityCacheBypassed() {
    static const bool bypass = [] {
        const char* value = std::getenv("TEMP_RECOMP_UTILITY_CACHE");
        return value && std::strcmp(value, "0") == 0;
    }();
    return bypass;
}
}
