// XBE image reader adapted from XboxXBERecomp (runtime/xbe/xbe.h).
// Portions copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace xbe {

constexpr uint32_t kRetailEntryKey = 0xA8FC57AB;
constexpr uint32_t kDebugEntryKey = 0x94859D4B;
constexpr uint32_t kRetailThunkKey = 0x5B6D40B6;
constexpr uint32_t kDebugThunkKey = 0xEFB1F152;

enum SectionFlags : uint32_t {
    kWritable = 1,
    kPreload = 2,
    kExecutable = 4,
    kInsertedFile = 8,
};

struct Section {
    std::string name;
    uint32_t flags = 0;
    uint32_t va = 0, vsize = 0;
    uint32_t raw = 0, rsize = 0;
};

struct Library {
    std::string name;
    uint16_t major = 0, minor = 0, build = 0, flags = 0;
};

struct Tls {
    uint32_t data_start = 0, data_end = 0, index_addr = 0, callbacks = 0, zero_fill = 0, characteristics = 0;
};

struct Image {
    std::vector<uint8_t> file;
    uint32_t base = 0, header_size = 0, image_size = 0;
    uint32_t entry = 0, kernel_thunk = 0, tls_addr = 0;
    uint32_t stack_commit = 0, heap_reserve = 0, heap_commit = 0;
    uint32_t cert = 0, title_id = 0, init_flags = 0;
    bool debug = false;
    std::vector<Section> sections;
    std::vector<Library> libraries;
    Tls tls;

    uint32_t U32(std::size_t offset) const {
        if (!Backed(offset, 4)) throw std::out_of_range("XBE raw word");
        return Word(offset);
    }

    // This maps the raw section length. SectionAt uses the virtual length.
    int64_t Offset(uint32_t va) const {
        if (Within(va, base, header_size)) return va - base;
        for (const auto& section : sections)
            if (Within(va, section.va, section.rsize)) return int64_t(section.raw) + (va - section.va);
        return -1;
    }

    const Section* SectionAt(uint32_t va) const {
        for (const auto& section : sections)
            if (Within(va, section.va, section.vsize)) return &section;
        return nullptr;
    }

    bool Read32(uint32_t va, uint32_t& out) const {
        const auto offset = Offset(va);
        if (offset < 0 || !Backed(static_cast<uint64_t>(offset), 4)) return false;
        out = Word(static_cast<std::size_t>(offset));
        return true;
    }

    std::string CStr(uint32_t va) const {
        const auto offset = Offset(va);
        if (offset < 0 || !Backed(static_cast<uint64_t>(offset), 1)) return {};
        const auto start = static_cast<std::size_t>(offset);
        const auto* text = reinterpret_cast<const char*>(file.data() + start);
        const auto remaining = file.size() - start;
        const auto* end = static_cast<const char*>(std::memchr(text, 0, remaining));
        return std::string(text, end ? std::size_t(end - text) : remaining);
    }

    bool Parse(std::vector<uint8_t> data, std::string& error) {
        Image parsed;
        parsed.file = std::move(data);
        if (!parsed.ParseOwned(error)) return false;
        *this = std::move(parsed);
        return true;
    }

private:
    static bool Within(uint32_t address, uint32_t start, uint32_t length) {
        return address >= start && address - start < length;
    }

    bool Backed(uint64_t offset, uint64_t count) const {
        return offset <= file.size() && count <= file.size() - offset;
    }

    uint16_t HalfWord(std::size_t offset) const {
        return uint16_t(file[offset] | (uint16_t(file[offset + 1]) << 8));
    }

    uint32_t Word(std::size_t offset) const {
        return HalfWord(offset) | (uint32_t(HalfWord(offset + 2)) << 16);
    }

    bool TableBacked(uint32_t address, uint32_t count, uint32_t record_size) const {
        return !count || (address >= base && Backed(address - base, uint64_t(count) * record_size));
    }

    bool ParseOwned(std::string& error) {
        constexpr uint32_t header_minimum = 0x180;
        const auto fail = [&](const char* message) {
            error = message;
            return false;
        };
        if (!Backed(0, header_minimum) || std::memcmp(file.data(), "XBEH", 4))
            return fail("not an XBE");
        base = Word(0x104);
        header_size = Word(0x108);
        image_size = Word(0x10C);
        if (header_size < header_minimum || !Backed(0, header_size))
            return fail("XBE header range exceeds file");
        cert = Word(0x118);
        const auto section_count = Word(0x11C), section_table = Word(0x120);
        init_flags = Word(0x124);
        const auto encoded_entry = Word(0x128), encoded_thunk = Word(0x158);
        tls_addr = Word(0x12C);
        stack_commit = Word(0x130);
        heap_reserve = Word(0x134);
        heap_commit = Word(0x138);
        const auto decode = [&](uint32_t entry_key, uint32_t thunk_key) {
            const auto decoded_entry = encoded_entry ^ entry_key;
            const auto decoded_thunk = encoded_thunk ^ thunk_key;
            if (!Within(decoded_entry, base, image_size) || !Within(decoded_thunk, base, image_size)) return false;
            entry = decoded_entry;
            kernel_thunk = decoded_thunk;
            return true;
        };
        if (!decode(kRetailEntryKey, kRetailThunkKey)) {
            if (!decode(kDebugEntryKey, kDebugThunkKey)) return fail("entry point key not recognised");
            debug = true;
        }

        if (!TableBacked(section_table, section_count, 56)) return fail("XBE section table exceeds file");
        sections.reserve(section_count);
        for (uint32_t i = 0; i < section_count; ++i) {
            const std::size_t offset = std::size_t(section_table - base) + std::size_t(i) * 56;
            Section section;
            section.flags = Word(offset);
            section.va = Word(offset + 4);
            section.vsize = Word(offset + 8);
            section.raw = Word(offset + 12);
            section.rsize = Word(offset + 16);
            if (section.rsize && !Backed(section.raw, section.rsize))
                return fail("XBE section payload exceeds file");
            const auto name_address = Word(offset + 20);
            if (Within(name_address, base, header_size)) {
                const auto name_offset = name_address - base;
                const auto* name = reinterpret_cast<const char*>(file.data() + name_offset);
                const auto* end = static_cast<const char*>(std::memchr(name, 0, header_size - name_offset));
                if (!end) return fail("unterminated XBE section name");
                section.name.assign(name, end);
            }
            sections.push_back(std::move(section));
        }

        const auto library_count = Word(0x160), library_table = Word(0x164);
        if (library_table) {
            if (!TableBacked(library_table, library_count, 16)) return fail("XBE library table exceeds file");
            libraries.reserve(library_count);
            for (uint32_t i = 0; i < library_count; ++i) {
                const std::size_t offset = std::size_t(library_table - base) + std::size_t(i) * 16;
                char name[9] = {};
                std::memcpy(name, file.data() + offset, 8);
                libraries.push_back({name, HalfWord(offset + 8), HalfWord(offset + 10),
                                     HalfWord(offset + 12), HalfWord(offset + 14)});
            }
        }

        if (cert >= base && Backed(cert - base, 12)) title_id = Word(std::size_t(cert - base) + 8);
        const auto tls_offset = tls_addr ? Offset(tls_addr) : -1;
        if (tls_offset >= 0) {
            if (!Backed(static_cast<uint64_t>(tls_offset), 24)) return fail("XBE TLS record exceeds file");
            const auto offset = static_cast<std::size_t>(tls_offset);
            tls = {Word(offset), Word(offset + 4), Word(offset + 8), Word(offset + 12),
                   Word(offset + 16), Word(offset + 20)};
        }
        return true;
    }
};

} // namespace xbe
