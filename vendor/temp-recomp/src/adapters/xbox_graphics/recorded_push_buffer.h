// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Push buffers a title records and replays: D3DFixup patches, and the jumps inside
// the buffer that a replay takes.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace xdk {

// Records of { bytes, offset into the push buffer, data } up to an all ones word.
inline void ApplyPushBufferFixup(std::span<const uint8_t> records, std::span<uint8_t> push) {
    size_t at = 0;
    const auto word = [&] {
        if (records.size() - at < 4) throw std::out_of_range("Push buffer fixup has no end");
        uint32_t value;
        std::memcpy(&value, records.data() + at, 4);
        at += 4;
        return value;
    };
    for (uint32_t bytes; (bytes = word()) != 0xffffffffu; at += bytes) {
        const uint32_t to = word();
        if (bytes > records.size() - at || to > push.size() || bytes > push.size() - to)
            throw std::out_of_range("Push buffer fixup leaves its buffers");
        std::memcpy(push.data() + to, records.data() + at, bytes);
    }
}

// Hands out the commands the hardware would fetch from a recorded push buffer, jumps followed, in runs of whole
// packets no longer than limit words. physical is the buffer's address as its jumps name it.
template <class Run>
void ReplayPushBuffer(std::span<const uint32_t> push, uint32_t physical, size_t limit, std::vector<uint32_t>& scratch,
                      Run&& run) {
    constexpr size_t longest = 0x7ff + 1;
    if (limit < longest) throw std::invalid_argument("Push buffer run is shorter than a packet");
    scratch.clear();
    uint32_t jumps = 0;
    for (size_t at = 0; at < push.size();) {
        const uint32_t header = push[at];
        if ((header & 3) == 1 || (header & 0xe0000003u) == 0x20000000u) {
            const uint32_t target = header & 0x1ffffffcu, offset = target - physical;
            // A loop would never end: it needs the title to change the buffer while the hardware reads it.
            if (target < physical || offset / 4 > push.size() || ++jumps > push.size())
                throw std::out_of_range("Push buffer jump leaves its buffer or repeats");
            at = offset / 4;
            continue;
        }
        if (header & 0xa0030003u) throw std::invalid_argument("Unknown command in a recorded push buffer");
        const size_t words = (header >> 18 & 0x7ff) + 1;
        if (words > push.size() - at) throw std::out_of_range("Recorded push buffer ends inside a packet");
        if (scratch.size() + words > limit) {
            run(std::span<const uint32_t>(scratch));
            scratch.clear();
        }
        scratch.insert(scratch.end(), push.begin() + at, push.begin() + at + words);
        at += words;
    }
    if (!scratch.empty()) run(std::span<const uint32_t>(scratch));
}

}  // namespace xdk
