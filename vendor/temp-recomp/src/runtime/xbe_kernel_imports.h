// Adapted from the boot loader in XboxXBERecomp (vendor/licenses/XboxXBERecomp/LICENSE).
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

// A bounded view of the import words, excluding their terminator. Boot owns
// this memory until binding is complete and the guest entry thread starts.
class XbeKernelImportTable {
public:
    static std::optional<XbeKernelImportTable> Inspect(std::span<uint8_t> image, uint32_t base,
                                                       uint32_t table_address) {
        if (table_address < base || image.size() > uint64_t(UINT32_MAX) + 1 - base) return std::nullopt;
        const size_t offset = table_address - base;
        if (offset >= image.size()) return std::nullopt;

        auto table = image.subspan(offset);
        for (size_t at = 0; table.size() - at >= WordBytes; at += WordBytes) {
            if (!ReadWord(table, at)) return XbeKernelImportTable(table.first(at));
        }
        return std::nullopt;
    }

    template<class Resolve>
    uint32_t Bind(Resolve&& resolve) const {
        uint32_t missing = 0;
        for (size_t at = 0; at < words_.size(); at += WordBytes) {
            const auto binding = resolve(ReadWord(words_, at) & 0x7fffffffu);
            for (size_t byte = 0; byte < WordBytes; ++byte)
                words_[at + byte] = uint8_t(binding.address >> (byte * 8));
            missing += !binding.implemented;
        }
        return missing;
    }

private:
    static constexpr size_t WordBytes = sizeof(uint32_t);
    std::span<uint8_t> words_;

    explicit XbeKernelImportTable(std::span<uint8_t> words) noexcept : words_(words) {}

    static uint32_t ReadWord(std::span<const uint8_t> bytes, size_t at) noexcept {
        return uint32_t(bytes[at]) | (uint32_t(bytes[at + 1]) << 8) |
               (uint32_t(bytes[at + 2]) << 16) | (uint32_t(bytes[at + 3]) << 24);
    }
};

template<class Resolve>
std::optional<uint32_t> BindXbeKernelImports(std::span<uint8_t> image, uint32_t base,
                                            uint32_t table_address, Resolve&& resolve) {
    const auto table = XbeKernelImportTable::Inspect(image, base, table_address);
    if (!table) return std::nullopt;
    return table->Bind(resolve);
}

} // namespace temp_recomp
