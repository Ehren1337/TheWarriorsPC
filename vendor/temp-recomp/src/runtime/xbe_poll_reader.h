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
// Adapted from the project's modified XboxXBERecomp queue polling runtime.
#pragma once

#include "xbe_runtime_image.h"

#include <cstdint>
#include <span>
#include <vector>

namespace temp_recomp {

class XbePollReader {
public:
    explicit XbePollReader(const xbe::RuntimeImage& image) : image_(image) {}

    std::span<const uint8_t> Code(uint32_t address, size_t count) {
        const auto* section = image_.SectionAt(address);
        const auto offset = image_.Offset(address);
        if (!section || !(section->flags & xbe::kExecutable) || offset < 0)
            return {};
        const auto raw = static_cast<size_t>(offset);
        const auto in_section = uint64_t(address) - section->va;
        if (raw > image_.RawSize() || count > image_.RawSize() - raw ||
            in_section > section->rsize || count > section->rsize - in_section)
            return {};

        const auto direct = image_.RawView(raw, count);
        if (direct.size() == count) return direct;
        auto& bytes = copied_code_.emplace_back(count);
        if (!image_.ReadRaw(raw, bytes)) return {};
        return bytes;
    }

    bool Import(uint32_t address, uint32_t ordinal) const {
        const auto first = image_.kernel_thunk;
        if (address < first || (address - first) % 4 || (address - first) / 4 >= 4096)
            return false;
        for (uint32_t at = first;; at += 4) {
            uint32_t value = 0;
            if (!image_.Read32(at, value) || !(value & 0x80000000u)) return false;
            if (at == address) return value == (0x80000000u | ordinal);
        }
    }

private:
    const xbe::RuntimeImage& image_;
    // A recognizer can retain several borrowed code spans while checking
    // callees. Moving a vector in this list keeps its payload address stable.
    std::vector<std::vector<uint8_t>> copied_code_;
};

} // namespace temp_recomp
