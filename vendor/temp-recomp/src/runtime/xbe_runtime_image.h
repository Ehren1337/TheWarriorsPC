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
        const auto raw = Unpacked();
        const Section* selected = nullptr;
        for (const auto& section : sections) {
            if (!(section.flags & kWritable) || !(section.flags & kPreload) ||
                section.raw < header_size || section.raw > raw.size() ||
                section.rsize > raw.size() - section.raw || section.rsize < 2 * 1024 * 1024)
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
            if (owned_.CanReuseForPacking())
                packed_ = temp_recomp::RetainedImage::Pack(owned_, selected->raw, selected->rsize);
            else
                packed_ = temp_recomp::RetainedImage::Pack(raw, selected->raw, selected->rsize);
        } catch (const std::bad_alloc&) {
            return 0;
        }
        if (!packed_) return 0;
        std::vector<uint8_t>().swap(file);
        return packed_->AllocatedBytes();
    }

    size_t RawSize() const noexcept { return packed_ ? packed_->Size() : Unpacked().size(); }

    const uint8_t* RawIdentity() const noexcept {
        return packed_ ? packed_->Direct(0, 1).data() : Unpacked().data();
    }

    std::span<const uint8_t> RawView(size_t offset, size_t count) const noexcept {
        if (packed_) return packed_->Direct(offset, count);
        const auto raw = Unpacked();
        if (offset > raw.size() || count > raw.size() - offset) return {};
        return raw.subspan(offset, count);
    }

    bool ReadRaw(size_t offset, std::span<uint8_t> out) const noexcept {
        if (packed_) return packed_->Copy(offset, out);
        const auto raw = Unpacked();
        if (offset > raw.size() || out.size() > raw.size() - offset) return false;
        if (!out.empty()) std::memcpy(out.data(), raw.data() + offset, out.size());
        return true;
    }

    uint32_t U32(uint32_t offset) const {
        if (!packed_ && !owned_.CanReuseForPacking()) return Image::U32(offset);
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
        if (!packed_ && !owned_.CanReuseForPacking()) return Image::CStr(va);
        const auto offset = Offset(va);
        if (offset < 0 || size_t(offset) >= RawSize()) return {};
        if (!packed_) {
            const auto bytes = Unpacked().subspan(size_t(offset));
            const auto* start = reinterpret_cast<const char*>(bytes.data());
            const auto* end = static_cast<const char*>(std::memchr(start, 0, bytes.size()));
            return std::string(start, end ? size_t(end - start) : bytes.size());
        }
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
        owned_ = {};
        packed_.reset();
        return true;
    }

    bool ParseOwned(temp_recomp::XbeImageBytes data, std::string& error) {
        if (!data.CanReuseForPacking()) return Parse(std::move(data).TakeHeap(), error);
        RuntimeImage parsed;
        if (!parsed.ParseMetadata(data.View(), error)) return false;
        parsed.owned_ = std::move(data);
        *this = std::move(parsed);
        return true;
    }

private:
    std::span<const uint8_t> Unpacked() const noexcept {
        return owned_.CanReuseForPacking() ? owned_.View() : std::span<const uint8_t>(file);
    }

    temp_recomp::XbeImageBytes owned_;
    std::optional<temp_recomp::RetainedImage> packed_;
};

} // namespace xbe
