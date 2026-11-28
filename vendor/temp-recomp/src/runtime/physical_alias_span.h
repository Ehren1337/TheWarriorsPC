#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>

namespace temp_recomp {

enum class PhysicalSpanRelation { Disjoint, Overlaps, Unknown };

// One physical span in a guest address space with exactly two views of
// physical RAM. Callers must prove the span's allocation is current and
// the queried address is mapped under the same lease. Addresses outside
// both windows must have ordinary, independent backing in that model.
class PhysicalAliasSpan {
public:
    static constexpr std::optional<PhysicalAliasSpan> Make(
        uint32_t first,uint32_t second,uint32_t mapping_bytes,
        uint32_t address,uint32_t bytes) noexcept {
        if (first>=second || !mapping_bytes || uint64_t(first)+mapping_bytes>second ||
            uint64_t(second)+mapping_bytes>GuestEnd || !bytes) return {};
        const uint64_t end=uint64_t(address)+bytes;
        for (const uint32_t view : {first,second}) {
            if (address>=view && end<=uint64_t(view)+mapping_bytes)
                return PhysicalAliasSpan(first,second,mapping_bytes,address-view,bytes);
        }
        return {};
    }

    // The input is the actual translated linear address of the access, with
    // segment base already applied. Unknown requires the caller's original
    // execution path, just like an access overlapping a deferred output.
    constexpr PhysicalSpanRelation Compare(uint32_t address,uint64_t bytes) const noexcept {
        if (!bytes || bytes>GuestEnd-address) return PhysicalSpanRelation::Unknown;
        const uint64_t end=uint64_t(address)+bytes;
        for (const uint32_t view : {first_,second_}) {
            const uint64_t view_end=uint64_t(view)+mapping_bytes_;
            if (address>=view_end || end<=view) continue;
            if (address<view || end>view_end) return PhysicalSpanRelation::Unknown;
            const uint32_t offset=address-view;
            return offset<uint64_t(offset_)+bytes_ && end-view>offset_
                ?PhysicalSpanRelation::Overlaps:PhysicalSpanRelation::Disjoint;
        }
        return PhysicalSpanRelation::Disjoint;
    }

private:
    static constexpr uint64_t GuestEnd=uint64_t(1)<<32;
    constexpr PhysicalAliasSpan(uint32_t first,uint32_t second,uint32_t mapping_bytes,
                                uint32_t offset,uint32_t bytes) noexcept:
        first_(first),second_(second),mapping_bytes_(mapping_bytes),offset_(offset),bytes_(bytes) {}
    uint32_t first_,second_,mapping_bytes_,offset_,bytes_;
};

} // namespace temp_recomp
