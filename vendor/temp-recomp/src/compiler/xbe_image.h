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
#include <span>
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
        if (!parsed.ParseMetadata(parsed.file, error)) return false;
        *this = std::move(parsed);
        return true;
    }

private:
    static bool Within(uint32_t address, uint32_t start, uint32_t length) {
        return address >= start && address - start < length;
    }

    static bool Backed(std::span<const uint8_t> bytes, uint64_t offset, uint64_t count) {
        return offset <= bytes.size() && count <= bytes.size() - offset;
    }

    bool Backed(uint64_t offset, uint64_t count) const {
        return Backed(file, offset, count);
    }

    static uint16_t HalfWord(std::span<const uint8_t> bytes, size_t offset) {
        return uint16_t(bytes[offset] | (uint16_t(bytes[offset + 1]) << 8));
    }

    static uint32_t Word(std::span<const uint8_t> bytes, size_t offset) {
        return HalfWord(bytes, offset) | (uint32_t(HalfWord(bytes, offset + 2)) << 16);
    }

    uint32_t Word(size_t offset) const { return Word(file, offset); }

protected:
    // Parse metadata into an unpublished object. The caller keeps ownership
    // of the raw bytes and moves this object into place only on success.
    bool ParseMetadata(std::span<const uint8_t> bytes, std::string& error) {
        const auto backed = [bytes](uint64_t offset, uint64_t count) { return Backed(bytes, offset, count); };
        const auto word = [bytes](size_t offset) { return Word(bytes, offset); };
        const auto half_word = [bytes](size_t offset) { return HalfWord(bytes, offset); };
        const auto table_backed = [this, &backed](uint32_t address, uint32_t count, uint32_t record_size) {
            return !count || (address >= base && backed(address - base, uint64_t(count) * record_size));
        };
        constexpr uint32_t header_minimum = 0x180;
        const auto fail = [&](const char* message) {
            error = message;
            return false;
        };
        if (!backed(0, header_minimum) || std::memcmp(bytes.data(), "XBEH", 4))
            return fail("not an XBE");
        base = word(0x104);
        header_size = word(0x108);
        image_size = word(0x10C);
        if (header_size < header_minimum || !backed(0, header_size))
            return fail("XBE header range exceeds file");
        cert = word(0x118);
        const auto section_count = word(0x11C), section_table = word(0x120);
        init_flags = word(0x124);
        const auto encoded_entry = word(0x128), encoded_thunk = word(0x158);
        tls_addr = word(0x12C);
        stack_commit = word(0x130);
        heap_reserve = word(0x134);
        heap_commit = word(0x138);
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

        if (!table_backed(section_table, section_count, 56)) return fail("XBE section table exceeds file");
        sections.reserve(section_count);
        for (uint32_t i = 0; i < section_count; ++i) {
            const std::size_t offset = std::size_t(section_table - base) + std::size_t(i) * 56;
            Section section;
            section.flags = word(offset);
            section.va = word(offset + 4);
            section.vsize = word(offset + 8);
            section.raw = word(offset + 12);
            section.rsize = word(offset + 16);
            if (section.rsize && !backed(section.raw, section.rsize))
                return fail("XBE section payload exceeds file");
            const auto name_address = word(offset + 20);
            if (Within(name_address, base, header_size)) {
                const auto name_offset = name_address - base;
                const auto* name = reinterpret_cast<const char*>(bytes.data() + name_offset);
                const auto* end = static_cast<const char*>(std::memchr(name, 0, header_size - name_offset));
                if (!end) return fail("unterminated XBE section name");
                section.name.assign(name, end);
            }
            sections.push_back(std::move(section));
        }

        const auto library_count = word(0x160), library_table = word(0x164);
        if (library_table) {
            if (!table_backed(library_table, library_count, 16)) return fail("XBE library table exceeds file");
            libraries.reserve(library_count);
            for (uint32_t i = 0; i < library_count; ++i) {
                const std::size_t offset = std::size_t(library_table - base) + std::size_t(i) * 16;
                char name[9] = {};
                std::memcpy(name, bytes.data() + offset, 8);
                libraries.push_back({name, half_word(offset + 8), half_word(offset + 10),
                                     half_word(offset + 12), half_word(offset + 14)});
            }
        }

        if (cert >= base && backed(cert - base, 12)) title_id = word(std::size_t(cert - base) + 8);
        const auto tls_offset = tls_addr ? Offset(tls_addr) : -1;
        if (tls_offset >= 0) {
            if (!backed(static_cast<uint64_t>(tls_offset), 24)) return fail("XBE TLS record exceeds file");
            const auto offset = static_cast<std::size_t>(tls_offset);
            tls = {word(offset), word(offset + 4), word(offset + 8), word(offset + 12),
                   word(offset + 16), word(offset + 20)};
        }
        return true;
    }
};

} // namespace xbe
