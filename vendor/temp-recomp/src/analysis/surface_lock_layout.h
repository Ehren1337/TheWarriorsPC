// Complete-body recognition, not an installed hook or permission to skip waits.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
namespace temp_recomp {
struct SurfaceLockLayoutBinding {
    uint32_t entry, layout, block_on_resource, format_table;
};
namespace surface_lock_detail {
inline uint32_t Word(std::span<const uint8_t> bytes, uint32_t at) {
    return uint32_t(bytes[at]) | uint32_t(bytes[at+1]) << 8 |
        uint32_t(bytes[at+2]) << 16 | uint32_t(bytes[at+3]) << 24;
}
template<size_t N>
inline uint64_t Shape(std::span<const uint8_t> bytes, const std::array<uint32_t,N>& relocations) {
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t i=0; i<bytes.size(); ++i) {
        bool relocated = false;
        for (uint32_t at : relocations) relocated |= i>=at && i<at+4;
        hash = (hash ^ (relocated ? 0 : bytes[i])) * 1099511628211ull;
    }
    return hash;
}
} // namespace surface_lock_detail
// The caller must independently admit executable ranges, the known XDK block
// binding, read-only format table, and absence of hooks/alternate entries before
// installing any runtime replacement. These facts alone authorize arithmetic only.
inline std::optional<SurfaceLockLayoutBinding> RecognizeSurfaceLockLayout(
    std::span<const uint8_t> lock, uint32_t entry,
    std::span<const uint8_t> layout, uint32_t layout_entry,
    uint32_t block_on_resource, uint32_t format_table) {
    using namespace surface_lock_detail;
    auto span = [](uint32_t a, uint32_t n) { return a>=0x10000 && uint64_t(a)+n<=0x100000000ull; };
    if (lock.size()!=155 || layout.size()!=547 || !span(entry,155) || !span(layout_entry,547) ||
        !span(block_on_resource,1) || !span(format_table,256)) return {};
    auto overlaps = [](uint32_t a, uint32_t n, uint32_t b, uint32_t m) {
        return uint64_t(a)<uint64_t(b)+m && uint64_t(b)<uint64_t(a)+n;
    };
    if (overlaps(entry,155,layout_entry,547) || overlaps(entry,155,format_table,256) ||
        overlaps(layout_entry,547,format_table,256) || overlaps(entry,155,block_on_resource,1) ||
        overlaps(layout_entry,547,block_on_resource,1)) return {};
    if (Shape(lock,std::array<uint32_t,3>{18,59,93})!=0xa8a7aad87e2ef079ull ||
        Shape(layout,std::array<uint32_t,1>{15})!=0x07b82840a8feff9dull) return {};
    if (entry+22+Word(lock,18)!=block_on_resource || entry+63+Word(lock,59)!=layout_entry ||
        Word(lock,93)!=format_table || Word(layout,15)!=format_table) return {};
    return SurfaceLockLayoutBinding{entry,layout_entry,block_on_resource,format_table};
}
} // namespace temp_recomp
