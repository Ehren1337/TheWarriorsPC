#pragma once

#include "movie_wait_recognition.h"

#include <array>
#include <vector>

namespace temp_recomp {

struct ResidentFileSlotPool {
    static constexpr uint32_t slot_size = 28;
    static constexpr uint32_t buffer_size = 4096;
    uint32_t opener, closer, flush;
    uint32_t slots, buffers, count;
};

struct ResidentFileOpenSite {
    uint32_t caller, call;
};

struct ResidentFileCloseSite {
    uint32_t caller, start, callback;
    ZydisRegister receiver;
};

struct ResidentFileSlotSites {
    ResidentFileSlotPool pool;
    std::vector<ResidentFileOpenSite> opens;
    std::vector<ResidentFileCloseSite> closes;
};

namespace resident_file_slot_detail {

using movie_wait_detail::Bytes;
using movie_wait_detail::Image;
using movie_wait_detail::Match;
using movie_wait_detail::Relative;
using movie_wait_detail::Word;

constexpr uint32_t open_size = 125, close_size = 51, flush_size = 102;

inline bool Writable(const Analysis& analysis, uint32_t at, uint64_t size) {
    const auto* section = analysis.img.SectionAt(at);
    return section && (section->flags & xbe::kWritable) &&
           uint64_t(at) + size <= uint64_t(section->va) + section->vsize &&
           uint64_t(at) + size <= uint64_t(analysis.img.base) + analysis.img.image_size;
}

inline std::optional<ResidentFileSlotPool> OpenPool(const Analysis& analysis, uint32_t opener) {
    constexpr auto slot_size = ResidentFileSlotPool::slot_size;
    constexpr auto buffer_size = ResidentFileSlotPool::buffer_size;
    const Image image(analysis);
    const auto bytes = image.Code(opener, open_size);
    if (!Match(bytes, open_size, {6,25,46,52,58,69,75,86,92,102,108,119}, 0x639774d0a936f48eull))
        return {};
    const uint32_t slots = Word(bytes, 6), buffers = Word(bytes, 25), high_water = Word(bytes, 108);
    if (buffers <= slots || (buffers - slots) % slot_size ||
        Word(bytes, 69) != buffers || Word(bytes, 86) != slots || Word(bytes, 119) != high_water)
        return {};
    constexpr std::array<std::pair<uint32_t, uint32_t>, 6> fields{
        {{46,12}, {52,16}, {58,20}, {75,4}, {92,24}, {102,8}}};
    for (const auto [operand, field] : fields)
        if (Word(bytes, operand) != uint64_t(slots) + field) return {};
    const uint32_t count = (buffers - slots) / slot_size;
    const uint64_t end = uint64_t(buffers) + uint64_t(count) * buffer_size;
    if (end > UINT32_MAX || ((slots | buffers | high_water) & 3) ||
        !Writable(analysis, slots, buffers - slots) || !Writable(analysis, buffers, end - buffers) ||
        !Writable(analysis, high_water, 4) || (uint64_t(high_water) + 4 > slots && high_water < end) ||
        !image.Body(opener, open_size) || !image.HasOnlyHeadEntry(opener, open_size))
        return {};
    return ResidentFileSlotPool{opener, 0, 0, slots, buffers, count};
}

inline std::optional<uint32_t> CloseFlush(const Image& image, uint32_t closer) {
    constexpr uint32_t call = 17;
    const auto bytes = image.Code(closer, close_size);
    if (!Match(bytes, close_size, {call + 1}, 0x200f09daa9d22fb1ull)) return {};
    const auto flush = Relative(bytes, closer, call + 1);
    if (!Match(image.Code(flush, flush_size), flush_size, {}, 0x732d294104f7ca5full) ||
        !image.CallAt(closer + call, flush) ||
        !image.Body(closer, close_size) || !image.HasOnlyHeadEntry(closer, close_size) ||
        !image.Body(flush, flush_size) || !image.HasOnlyHeadEntry(flush, flush_size))
        return {};
    return flush;
}

struct CloseTail {
    uint32_t size, final_store;
    ZydisRegister receiver;
};

// Read the handle and its vtable, call [vtable+0x14], then clear both
// fields of the same slot. Record the receiver at the original callback.
inline std::optional<CloseTail> ReadCloseTail(Bytes bytes) {
    if (bytes.size() < 25 || bytes[0] != 0x8b || (bytes[1] & 0xc0) != 0x40 ||
        bytes[2] != 4 || bytes[3] != 0x8b || (bytes[4] & 0xc0) != 0)
        return {};
    const unsigned slot = bytes[1] & 7, handle = (bytes[1] >> 3) & 7, table = (bytes[4] >> 3) & 7;
    if (slot == 4 || slot == 5 || handle == 4 || table == 4 ||
        handle == slot || table == slot || handle == table || (bytes[4] & 7) != slot)
        return {};
    if (bytes[5] != (0x50u | handle) || bytes[6] != 0xff || bytes[7] != (0x50u | table) ||
        bytes[8] != 0x14 || bytes[9] != 0x83 || bytes[10] != 0xc4 || bytes[11] != 4)
        return {};
    uint32_t clear = 12;
    if (bytes[clear] == 0x5f && slot != 7) {
        ++clear;
    } else if ((bytes[clear] == 0x8b && bytes[clear + 1] == 0xcd) ||
               (bytes[clear] == 0x89 && bytes[clear + 1] == 0xe9)) {
        if (slot == 1) return {};
        clear += 2;
    }
    if (bytes.size() < clear + 13 || bytes[clear] != 0xc7 ||
        bytes[clear+1] != (0x40u | slot) || bytes[clear+2] != 4 ||
        Word(bytes, clear + 3) != UINT32_MAX || bytes[clear+7] != 0xc7 ||
        bytes[clear+8] != slot || Word(bytes, clear + 9) != 0)
        return {};
    constexpr std::array registers{ZYDIS_REGISTER_EAX, ZYDIS_REGISTER_ECX, ZYDIS_REGISTER_EDX,
        ZYDIS_REGISTER_EBX, ZYDIS_REGISTER_ESP, ZYDIS_REGISTER_EBP, ZYDIS_REGISTER_ESI, ZYDIS_REGISTER_EDI};
    return CloseTail{clear + 13, clear + 7, registers[slot]};
}

}  // namespace resident_file_slot_detail

// Identify decoded sites for later lifetime qualification. The instruction
// shapes do not establish which live address the caller places in a receiver.
inline std::optional<ResidentFileSlotSites> FindResidentFileSlotSites(const Analysis& analysis) {
    namespace detail = resident_file_slot_detail;
    const detail::Image image(analysis);
    std::optional<ResidentFileSlotPool> pool;
    uint32_t closer = 0, flush = 0;
    for (uint32_t entry : analysis.functions) {
        if (analysis.speculative_gap_entries.contains(entry)) continue;
        if (auto open = detail::OpenPool(analysis, entry)) {
            if (pool) return {};
            pool = open;
        }
        if (auto close = detail::CloseFlush(image, entry)) {
            if (closer) return {};
            closer = entry;
            flush = *close;
        }
    }
    if (!pool || !closer) return {};
    pool->closer = closer;
    pool->flush = flush;
    ResidentFileSlotSites sites{*pool, {}, {}};

    std::map<uint32_t, detail::CloseTail> tails;
    for (const auto& [at, insn] : analysis.insns_) {
        if (insn.len != 3 || insn.flow != Flow::Normal) continue;
        const auto lead = image.Code(at, 3);
        if (lead.empty() || lead[0] != 0x8b || lead[2] != 4) continue;
        auto tail = detail::ReadCloseTail(image.Code(at, 27));
        if (!tail || !image.Instructions(at, tail->size, false) ||
            !image.HasOnlyHeadEntry(at, tail->size))
            continue;
        const auto* callback = analysis.InsnAt(at + 6);
        if (callback && callback->flow == Flow::CallIndirect && callback->len == 3)
            tails.emplace(at, *tail);
    }
    for (uint32_t entry : analysis.functions) {
        if (analysis.speculative_gap_entries.contains(entry)) continue;
        const auto body = analysis.Body(entry);
        if (body.empty()) continue;
        for (uint32_t at : body) {
            const auto* insn = analysis.InsnAt(at);
            if (insn && insn->flow == Flow::Call && insn->target == pool->opener &&
                image.CallAt(at, pool->opener) && image.Instructions(at, insn->len, false) &&
                std::binary_search(body.begin(), body.end(), at + insn->len))
                sites.opens.push_back({entry, at});
            if (const auto it = tails.find(at); it != tails.end() &&
                std::binary_search(body.begin(), body.end(), at + it->second.final_store))
                sites.closes.push_back({entry, at, at + 6, it->second.receiver});
        }
    }
    if (sites.opens.empty() || sites.closes.empty()) return {};
    return sites;
}

}  // namespace temp_recomp
