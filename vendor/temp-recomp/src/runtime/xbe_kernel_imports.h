// Adapted from the boot loader in XboxXBERecomp (vendor/xbox-xbe-recomp/LICENSE).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace temp_recomp {

struct KernelImportBinding {
    uint32_t address;
    bool implemented;
};

// Boot owns the loaded image exclusively until the guest entry thread starts.
// Check the whole table before publishing any native thunk or data address.
template<class Resolve>
std::optional<uint32_t> BindXbeKernelImports(std::span<uint8_t> image, uint32_t base,
                                            uint32_t table_address, Resolve&& resolve) {
    if (table_address < base || image.size() > uint64_t(UINT32_MAX) + 1 - base) return std::nullopt;
    const size_t offset = table_address - base;
    if (offset >= image.size()) return std::nullopt;

    auto table = image.subspan(offset);
    const auto read = [&](size_t at) {
        return uint32_t(table[at]) | (uint32_t(table[at + 1]) << 8) |
               (uint32_t(table[at + 2]) << 16) | (uint32_t(table[at + 3]) << 24);
    };
    constexpr size_t word_bytes = sizeof(uint32_t);
    size_t end = 0;
    while (table.size() - end >= word_bytes && read(end) != 0) end += word_bytes;
    if (table.size() - end < word_bytes) return std::nullopt;

    uint32_t missing = 0;
    for (size_t at = 0; at < end; at += word_bytes) {
        const auto binding = resolve(read(at) & 0x7fffffffu);
        for (size_t byte = 0; byte < word_bytes; ++byte)
            table[at + byte] = uint8_t(binding.address >> (byte * 8));
        missing += !binding.implemented;
    }
    return missing;
}

} // namespace temp_recomp
