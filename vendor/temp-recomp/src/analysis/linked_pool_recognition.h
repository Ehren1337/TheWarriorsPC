#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

// Identifies a source allocator family and its observation sites. Live
// ownership of the allocator's backing and writes requires a separate proof.
struct LinkedPoolAllocatorCandidate {
    uint32_t initialize, reset, reset_caller, allocate, release, insert, search;
    uint32_t inserted_head_store, removed_link_store, last_return, release_fallback;
    uint32_t root_offset, root_stride, node_prefix;
    std::array<uint32_t, 10> widths;
};

namespace linked_pool_detail {

namespace decoded = movie_wait_detail;

inline bool Body(const decoded::Image& image, uint32_t entry, uint32_t size,
                 uint64_t signature, std::initializer_list<size_t> relocated = {}) {
    return decoded::Match(image.Code(entry, size), size, relocated, signature) &&
        image.Body(entry, size) && image.HasOnlyHeadEntry(entry, size);
}

inline uint32_t Call(const decoded::Image& image, decoded::Bytes bytes, uint32_t entry, uint32_t at) {
    const uint32_t target = decoded::Relative(bytes, entry, at + 1);
    return image.CallAt(entry + at, target) ? target : 0;
}

inline bool Initializer(const Analysis& analysis, const decoded::Image& image, uint32_t entry) {
    constexpr uint32_t size = 314;
    if (!Body(image, entry, size, 0x1e1a05030fdfc7bbull, {2, 8, 0x109, 0x118, 0x120, 0x126, 0x135}))
        return false;
    const auto bytes = image.Code(entry, size);
    const uint32_t table = decoded::Word(bytes, 2);
    const auto* section = analysis.img.SectionAt(table);
    uint32_t first_slot;
    if (!section || (section->flags & xbe::kWritable) || !analysis.img.Read32(table, first_slot)) return false;
    const uint32_t cell = decoded::Word(bytes, 8);
    const uint32_t owner = decoded::Word(bytes, 0x109);
    const uint32_t secondary = decoded::Word(bytes, 0x126);
    return cell != owner && cell != secondary && owner != secondary &&
        decoded::SameCell(image, bytes, {8, 0x120}) && decoded::SameCell(image, bytes, {0x109, 0x118}) &&
        decoded::SameCell(image, bytes, {0x126, 0x135});
}

struct ResetCall {
    uint32_t caller, reset, diagnostic;
};

inline std::optional<ResetCall> FindReset(const decoded::Image& image, uint32_t entry) {
    constexpr uint32_t size = 77;
    if (!Body(image, entry, size, 0x79517d998f7f3e90ull, {0xe, 0x1f, 0x3f, 0x46})) return {};
    const auto bytes = image.Code(entry, size);
    const auto reservation = Call(image, bytes, entry, 0xd);
    const auto diagnostic = Call(image, bytes, entry, 0x1e);
    const auto reset = Call(image, bytes, entry, 0x45);
    if (!reservation || !diagnostic || !reset || !image.WritableWord(decoded::Word(bytes, 0x3f)) ||
        !Body(image, reset, 122, 0x1a436a53e9d9ac9bull)) return {};
    return ResetCall{entry, reset, diagnostic};
}

struct AllocationCalls {
    uint32_t allocate, insert, general_size, general_commit, diagnostic;
};

inline std::optional<AllocationCalls> FindAllocation(const decoded::Image& image, uint32_t entry) {
    constexpr uint32_t size = 636;
    const auto bytes = image.Code(entry, size);
    // The pool insert is reached in the first branch. The untouched general
    // heap can contain a separately emitted alignment entry. Check its bytes
    // and known calls without claiming a single-entry general heap.
    constexpr uint32_t pool_prefix = 0x32;
    if (!decoded::Match(bytes, size, {0x1b, 0x27, 0xf2, 0x16a, 0x183, 0x1fc, 0x206, 0x236},
                        0x319d0bdad6c51a66ull) ||
        !image.Instructions(entry, pool_prefix, true) || !image.HasOnlyHeadEntry(entry, pool_prefix)) return {};
    const uint32_t insert = Call(image, bytes, entry, 0x26);
    const uint32_t general_size = Call(image, bytes, entry, 0xf1);
    const uint32_t general_commit = Call(image, bytes, entry, 0x169);
    const uint32_t diagnostic = Call(image, bytes, entry, 0x1fb);
    if (!insert || !general_size || !general_commit || !diagnostic || !Call(image, bytes, entry, 0x1a) ||
        diagnostic != Call(image, bytes, entry, 0x235) || !decoded::SameCell(image, bytes, {0x183, 0x206}) ||
        !Body(image, insert, 168, 0x63087f1c27ad81dfull, {0x59}) ||
        Call(image, image.Code(insert, 168), insert, 0x58) != entry) return {};
    return AllocationCalls{entry, insert, general_size, general_commit, diagnostic};
}

inline std::optional<LinkedPoolAllocatorCandidate> FindRelease(const decoded::Image& image, uint32_t entry,
        uint32_t initialize, const ResetCall& reset, const AllocationCalls& allocation) {
    constexpr uint32_t size = 542;
    if (!Body(image, entry, size, 0xb2b294772861bb60ull,
              {0x1b, 0x31, 0x47, 0x5d, 0x73, 0x89, 0x9f, 0xb5, 0xcb, 0xe1, 0x120, 0x17c, 0x1d9, 0x214}))
        return {};
    const auto bytes = image.Code(entry, size);
    const uint32_t search = Call(image, bytes, entry, 0x1a);
    if (!search || !Body(image, search, 140, 0xd44bad760cbae624ull, {0x82})) return {};
    const auto search_bytes = image.Code(search, 140);
    if (Call(image, search_bytes, search, 0x81) != entry || !Call(image, bytes, entry, 0x11f) ||
        Call(image, bytes, entry, 0x17b) != allocation.general_size ||
        Call(image, bytes, entry, 0x1d8) != allocation.general_size ||
        Call(image, bytes, entry, 0x213) != allocation.general_commit) return {};

    const auto initialized = image.Code(initialize, 314);
    const auto cleared = image.Code(reset.reset, 122);
    const uint32_t root_offset = decoded::Word(bytes, 0x14);
    const uint32_t root_stride = decoded::Word(bytes, 0x2a) - root_offset;
    std::array<uint32_t, 10> widths{};
    for (uint32_t pool = 0; pool < widths.size(); ++pool) {
        const uint32_t root = root_offset + root_stride * pool;
        if (Call(image, bytes, entry, 0x1a + 0x16 * pool) != search ||
            decoded::Word(bytes, 0x14 + 0x16 * pool) != root ||
            decoded::Word(initialized, 0x19 + 0x18 * pool) != root ||
            decoded::Word(cleared, 0xd + 6 * pool) != root) return {};
        const uint32_t first = 0x2d + 0x18 * pool;
        widths[pool] = uint32_t(initialized[first]) | uint32_t(initialized[first + 1]) << 8;
    }
    return LinkedPoolAllocatorCandidate{initialize, reset.reset, reset.caller, allocation.allocate, entry,
        allocation.insert, search, allocation.insert + 0x78, search + 0x7a, entry + 0xe5, entry + 0xed,
        root_offset, root_stride, search_bytes[9], widths};
}

} // namespace linked_pool_detail

inline std::vector<LinkedPoolAllocatorCandidate> FindLinkedPoolAllocatorCandidates(const Analysis& analysis) {
    using namespace linked_pool_detail;
    const decoded::Image image(analysis);
    std::vector<uint32_t> initializers, releases;
    std::vector<ResetCall> resets;
    std::vector<AllocationCalls> allocations;
    for (const uint32_t entry : analysis.functions) {
        const auto bytes = image.Code(entry, 2);
        if (bytes.size() != 2) continue;
        if (bytes[0] == 0xc7 && bytes[1] == 0x00 && Initializer(analysis, image, entry))
            initializers.push_back(entry);
        if (bytes[0] == 0x8b && bytes[1] == 0x47)
            if (const auto reset = FindReset(image, entry)) resets.push_back(*reset);
        if (bytes[0] == 0x83 && bytes[1] == 0xec)
            if (const auto allocation = FindAllocation(image, entry)) allocations.push_back(*allocation);
        if (bytes[0] == 0x53 && bytes[1] == 0x8b) releases.push_back(entry);
    }
    if (initializers.size() != 1 || resets.size() != 1 || allocations.size() != 1 ||
        resets.front().diagnostic != allocations.front().diagnostic) return {};
    std::vector<LinkedPoolAllocatorCandidate> candidates;
    for (const uint32_t entry : releases)
        if (const auto candidate = FindRelease(image, entry, initializers.front(), resets.front(), allocations.front()))
            candidates.push_back(*candidate);
    return candidates.size() == 1 ? candidates : std::vector<LinkedPoolAllocatorCandidate>{};
}

} // namespace temp_recomp
