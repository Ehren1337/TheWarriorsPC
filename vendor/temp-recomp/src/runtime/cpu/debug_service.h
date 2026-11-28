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
// Moved from the project's bundled XboxXBERecomp runtime/cpu/debug_service.h.
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace x86_debug {
// This Xbox service consumes an ANSI_STRING in ECX, not a host C string or the
// Windows debug-print pointer/length register convention. The caller owns the
// backing lease; copy exactly Length bytes before releasing it or logging.
template<class Memory>
std::string PrintMessage(uint32_t service, uint32_t descriptor, const Memory& memory) {
    if (service != 1) throw std::invalid_argument("Unsupported Xbox debugger service");
    if (!descriptor || !memory.Contains(descriptor, 8))
        throw std::invalid_argument("Unmapped Xbox debug string descriptor");
    const uint32_t length = memory.Read16(descriptor);
    const uint32_t data = memory.Read32(descriptor + 4);
    if (!length) return {};
    if (!data || uint64_t(data) + length > 0x100000000ull || !memory.Contains(data, length))
        throw std::invalid_argument("Unmapped Xbox debug string bytes");
    return memory.Copy(data, length);
}
inline std::string LogText(const std::string& bytes) {
    std::string text;
    for (const char c : bytes) {
        if (!c) text += "\\0";
        else text += c;
    }
    return text;
}
}
