// From the project's modified XboxXBERecomp runtime. Existing terms apply.
// The shared XBE reader carries the bundled MIT notice.
#pragma once

#include "../compiler/xbe_image.h"
#include "../storage/retained_image.h"

#include <new>
#include <stdexcept>
#include <utility>

namespace xbe {

struct RuntimeImage : Image {
    // Boot alone may compact backing before publishing the runtime image.
    // Compiler inputs keep the ordinary flat XBE reader.
    size_t CompactRawStorage() {
        if (packed_) return packed_->AllocatedBytes();
        const Section* selected = nullptr;
        for (const auto& section : sections) {
            if (!(section.flags & kWritable) || !(section.flags & kPreload) ||
                section.raw < header_size || section.raw > file.size() ||
                section.rsize > file.size() - section.raw || section.rsize < 2 * 1024 * 1024)
                continue;
            const uint64_t end = uint64_t(section.raw) + section.rsize;
            const bool overlaps = std::any_of(sections.begin(), sections.end(), [&](const Section& other) {
                return &section != &other && other.rsize && other.raw < end &&
                       uint64_t(other.raw) + other.rsize > section.raw;
            });
            if (!overlaps && (!selected || section.rsize > selected->rsize)) selected = &section;
        }
        if (!selected) return 0;
        try {
            packed_ = temp_recomp::RetainedImage::Pack(file, selected->raw, selected->rsize);
        } catch (const std::bad_alloc&) {
            return 0;
        }
        if (!packed_) return 0;
        std::vector<uint8_t>().swap(file);
        return packed_->AllocatedBytes();
    }

    size_t RawSize() const noexcept { return packed_ ? packed_->Size() : file.size(); }

    const uint8_t* RawIdentity() const noexcept {
        return packed_ ? packed_->Direct(0, 1).data() : file.data();
    }

    std::span<const uint8_t> RawView(size_t offset, size_t count) const noexcept {
        if (packed_) return packed_->Direct(offset, count);
        if (offset > file.size() || count > file.size() - offset) return {};
        return std::span(file).subspan(offset, count);
    }

    bool ReadRaw(size_t offset, std::span<uint8_t> out) const noexcept {
        if (packed_) return packed_->Copy(offset, out);
        if (offset > file.size() || out.size() > file.size() - offset) return false;
        if (!out.empty()) std::memcpy(out.data(), file.data() + offset, out.size());
        return true;
    }

    uint32_t U32(uint32_t offset) const {
        if (!packed_) return Image::U32(offset);
        uint32_t value;
        if (!ReadRaw(offset, {reinterpret_cast<uint8_t*>(&value), sizeof(value)}))
            throw std::out_of_range("XBE raw word");
        return value;
    }

    bool Read32(uint32_t va, uint32_t& out) const {
        const auto offset = Offset(va);
        if (offset < 0 || offset + 4 > int64_t(RawSize())) return false;
        out = U32(uint32_t(offset));
        return true;
    }

    std::string CStr(uint32_t va) const {
        if (!packed_) return Image::CStr(va);
        const auto offset = Offset(va);
        if (offset < 0) return {};
        std::string text;
        for (auto at = size_t(offset); at < RawSize(); ++at) {
            uint8_t byte;
            if (!ReadRaw(at, {&byte, 1}) || !byte) break;
            text += char(byte);
        }
        return text;
    }

    bool Parse(std::vector<uint8_t> data, std::string& error) {
        if (!Image::Parse(std::move(data), error)) return false;
        packed_.reset();
        return true;
    }

private:
    std::optional<temp_recomp::RetainedImage> packed_;
};

} // namespace xbe
