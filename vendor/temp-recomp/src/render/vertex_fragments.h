// Native linking of precompiled vertex-program fragments. No guest addresses,
// allocator, renderer state or hardware-specific instruction optimizer.
#pragma once
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace temp_recomp {
struct VertexFragment { std::span<const uint32_t> program; }; // Header + 4 words/instruction.
enum class VertexLinkStatus { Unsupported, NeedSpace, Linked };
struct VertexLinkResult {
    VertexLinkStatus status = VertexLinkStatus::Unsupported;
    uint32_t required_bytes = 0, instructions = 0;
};

inline bool VertexLinkOverlap(const void* a, size_t an, const void* b, size_t bn) {
    const auto av = reinterpret_cast<uintptr_t>(a), bv = reinterpret_cast<uintptr_t>(b);
    if (!an || !bn) return false;
    if (an > UINTPTR_MAX - av || bn > UINTPTR_MAX - bv) return true;
    return av < bv + bn && bv < av + an;
}

// Equivalent to the original linker's non-optimizing instruction assembly for
// admitted nonempty, nonaliasing spans. The caller decides whether an optimized
// source program may be replaced; this function makes NO such equivalence claim.
// No writes on malformed inputs, unsupported aliases or insufficient capacity.
inline VertexLinkResult LinkVertexFragments(std::span<const VertexFragment> fragments,
                                           std::span<uint32_t> destination) {
    VertexLinkResult result;
    if (fragments.empty() || fragments.size() > SIZE_MAX / sizeof(VertexFragment)) return result;
    uint64_t count = 0;
    for (const auto& f : fragments) {
        if (f.program.empty()) return result;
        const uint32_t n = f.program[0] >> 16;
        if (!n || uint64_t(n) * 4 + 1 > f.program.size()) return result;
        count += n;
        if (count > UINT16_MAX) return result;
    }
    const uint32_t bytes = 4 + uint32_t(count) * 16;
    // Reject all aliases before considering size or writing the header. Sources
    // may alias one another, but a destination cannot destroy later input data
    // or the descriptors driving the operation.
    if (VertexLinkOverlap(destination.data(), bytes, fragments.data(), fragments.size_bytes())) return result;
    for (const auto& f : fragments) {
        const size_t read_bytes = 4 + size_t(f.program[0] >> 16) * 16;
        if (VertexLinkOverlap(destination.data(), bytes, f.program.data(), read_bytes)) return result;
    }
    result.required_bytes = bytes;
    result.instructions = uint32_t(count);
    if (destination.size() < size_t(count) * 4 + 1) {
        result.status = VertexLinkStatus::NeedSpace;
        return result;
    }
    size_t at = 1;
    for (const auto& f : fragments) {
        const size_t words = size_t(f.program[0] >> 16) * 4;
        std::memcpy(destination.data() + at, f.program.data() + 1, words * sizeof(uint32_t));
        at += words;
        destination[at - 1] &= ~1u; // Remove each source fragment's terminator.
    }
    destination[0] = (uint32_t(count) << 16) | (fragments[0].program[0] & 0xffffu);
    destination[at - 1] |= 1u;
    result.status = VertexLinkStatus::Linked;
    return result;
}
} // namespace temp_recomp
