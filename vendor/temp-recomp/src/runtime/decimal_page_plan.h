#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace temp_recomp {

struct GuestSpan {
    uint32_t address;
    uint32_t bytes;
};

template<size_t Count>
struct GuestPagePlan {
    std::array<uint32_t, Count * 2> pages{};
    size_t used = 0;
    bool valid = false;
};

template<size_t Count>
consteval GuestPagePlan<Count> PlanGuestPages(const std::array<GuestSpan, Count>& spans) {
    constexpr uint64_t page_bytes = 4096;
    GuestPagePlan<Count> plan;
    for (const auto [address, bytes] : spans) {
        const uint64_t end = uint64_t(address) + bytes;
        if (!bytes || bytes > page_bytes || end > (uint64_t(1) << 32)) return {};
        for (uint64_t page = address / page_bytes; page <= (end - 1) / page_bytes; ++page) {
            const auto base = uint32_t(page * page_bytes);
            bool listed = false;
            for (size_t i = 0; i < plan.used; ++i) listed |= plan.pages[i] == base;
            if (!listed) plan.pages[plan.used++] = base;
        }
    }
    plan.valid = true;
    return plan;
}

// Only checks commitment. Table contents remain the caller's live reads.
template<auto Plan, class Lease>
bool VerifyGuestPages(const Lease& lease) {
    if constexpr (!Plan.valid) return false;
    return [&]<size_t... Index>(std::index_sequence<Index...>) {
        return (lease.Contains(Plan.pages[Index], 1) && ...);
    }(std::make_index_sequence<Plan.used>{});
}

} // namespace temp_recomp
