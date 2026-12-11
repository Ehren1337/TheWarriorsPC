// Releasing the older library's (3925) device. The reference count first; on the last reference the
// references the original teardown drops on bound resources, with its masks and order, and the
// allocations it returns. Hardware waits and the display shutdown belong to the native adapter, which
// also runs the original routines that destroy a resource and free the title-heap light table.
#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

struct DeviceReleaseLayout3925 {
    static constexpr uint32_t bytes = 0x2b90, reference = 0x408, time = 0x1c, target = 0x40c, depth = 0x410;
    static constexpr uint32_t index = 0x47c, textures = 0xba0, palettes = 0xbb0, stages = 4;
    static constexpr uint32_t lights = 0x480, contiguous = 0x48c, contiguous_count = 16, contiguous_tail = 0x2b84;
    static constexpr uint32_t push_base = 0x10, streams = 16, stream_bytes = 12, stream_resource = 8;
};

// The references left; at zero the caller retires the device. As in the original, the count is written
// only while references remain: retirement clears the whole device.
template<class Read, class Write>
uint32_t DropDeviceReference3925(uint32_t device, uint32_t publication, Read read, Write write) {
    using L = DeviceReleaseLayout3925;
    if (!device || read(publication) != device) throw std::logic_error("Older device release without its device");
    const uint32_t references = read(device + L::reference);
    if (!references) throw std::logic_error("Older device released with no reference");
    if (references > 1) write(device + L::reference, references - 1);
    return references - 1;
}

struct DeviceRetirementPlan3925 {
    std::vector<std::pair<uint32_t, uint32_t>> writes;  // resource common words and last-use stamps
    std::vector<uint32_t> destroy;                      // resources only the device still held, in the original's order
    std::vector<uint32_t> contiguous;                   // allocations the original frees with MmFreeContiguousMemory
    uint32_t lights = 0;                                // the light table, freed last with LocalFree
};

template<class Read>
DeviceRetirementPlan3925 PlanDeviceRetirement3925(uint32_t device, uint32_t streams, Read read) {
    using L = DeviceReleaseLayout3925;
    constexpr uint32_t internal = 0x80000, internal_mask = 0x780000, references = 0x78ffff;
    std::map<uint32_t, uint32_t> words;
    const auto word = [&](uint32_t at) {
        const auto it = words.find(at);
        return it == words.end() ? read(at) : it->second;
    };
    DeviceRetirementPlan3925 plan;
    const auto drop = [&](uint32_t resource) {
        if (!resource) return;
        const uint32_t common = word(resource);
        if (!(common & internal_mask)) throw std::logic_error("Older device binding has no internal reference");
        words[resource] = common - internal;
        if (!((common - internal) & references)) plan.destroy.push_back(resource);
    };

    const uint32_t stamp = read(device + L::time);
    for (const uint32_t slot : {L::target, L::depth}) {
        const uint32_t surface = read(device + slot);
        // The device's own framebuffer records and their storage go with the device.
        if (!surface || (surface >= device && surface - device < L::bytes)) continue;
        const uint32_t parent = word(surface + 20);
        words[(parent ? parent : surface) + 8] = stamp;
        const uint32_t common = word(surface);
        if (!(common & internal_mask)) throw std::logic_error("Older device target has no internal reference");
        if ((common & internal_mask) == internal) {
            if ((common & 0x70000) == 0x50000 && parent) drop(parent);
            if (!(common & 0xffff)) {  // destroyed with its last count still in the word
                plan.destroy.push_back(surface);
                continue;
            }
        }
        words[surface] = common - internal;
    }
    drop(read(device + L::index));
    for (uint32_t stage = 0; stage < L::stages; ++stage) {
        drop(read(device + L::textures + stage * 4));
        drop(read(device + L::palettes + stage * 4));
    }
    for (uint32_t stream = 0; stream < L::streams; ++stream)
        drop(read(streams + stream * L::stream_bytes + L::stream_resource));
    plan.lights = read(device + L::lights);

    for (uint32_t slot = 0; slot < L::contiguous_count; ++slot)
        if (const uint32_t allocation = read(device + L::contiguous + slot * 4)) plan.contiguous.push_back(allocation);
    for (const uint32_t field : {L::contiguous_tail, L::push_base})
        if (const uint32_t allocation = read(device + field)) plan.contiguous.push_back(allocation);
    plan.writes.assign(words.begin(), words.end());
    return plan;
}

}  // namespace temp_recomp
