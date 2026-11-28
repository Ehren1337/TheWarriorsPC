#pragma once

#include "binary32_operand_bounds.h"
#include "indexed_packer_rows.h"

#include <algorithm>
#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace temp_recomp {

struct IndexedPackerGpuInput {
    uint32_t columns, rows, leading, rounding;
    std::optional<IndexedPackerRows> encoding = std::nullopt;
};

// Own the producer bytes independently of the guest mapping and renderer.
// Capture needs exclusive source access. Finalize then adds the original
// continuation's indices before either the GPU or the caller sees the packet.
class IndexedPackerPacket {
public:
    struct Column {
        uint32_t source, first, rows, destination;
        uint32_t unused0, unused1, coefficient, unused2;
    };
    static_assert(sizeof(Column) == 32);

    static std::optional<IndexedPackerPacket> Build(
        IndexedPackerRows layout, uint32_t columns, uint32_t rows, uint32_t leading,
        std::span<const uint8_t> source, uint32_t column_stride, std::span<const uint8_t> prefix,
        uint32_t coefficient, uint32_t rounding, uint32_t index_count, uint32_t maximum_bytes) {
        if (!indexed_packer_detail::ValidRows(layout) || !columns || !rows || rounding > 3 ||
            !index_count || (index_count & 1) || coefficient != 0x437f0000u) return {};

        const uint64_t vertices = uint64_t(columns) * rows;
        const uint64_t column_bytes = uint64_t(rows) * layout.source_stride;
        if (vertices + leading > 65536 || column_bytes > column_stride ||
            (columns - 1) * uint64_t(column_stride) + column_bytes != source.size() ||
            uint64_t(leading) * layout.packed_stride != prefix.size()) return {};

        const uint64_t headers = uint64_t(columns) * sizeof(Column);
        const uint64_t index_source = headers + vertices * layout.source_stride;
        const uint64_t prefix_source = index_source + uint64_t(index_count) * sizeof(uint16_t);
        const uint64_t bytes = prefix_source + prefix.size();
        if (bytes > maximum_bytes) return {};

        const auto limit = *Binary32MagnitudeLimit::Make(0x55800000u);
        auto packet = std::make_shared<std::vector<uint8_t>>();
        packet->reserve(size_t(bytes));
        packet->resize(size_t(headers));
        for (uint32_t column = 0; column < columns; ++column) {
            const auto raw = source.subspan(size_t(column) * column_stride, size_t(column_bytes));
            const uint32_t position = uint32_t(packet->size());
            packet->insert(packet->end(), raw.begin(), raw.end());
            const auto colors = std::span(*packet).subspan(position + layout.color_source);
            if (!limit.ContainsRowPrefixes<3>(colors, rows, layout.source_stride)) return {};

            const Column row{position, 0, rows, (leading + column * rows) * layout.packed_stride,
                             0, 0, coefficient, 0};
            std::memcpy(packet->data() + column * sizeof(Column), &row, sizeof(row));
        }
        packet->resize(size_t(prefix_source));
        if (!prefix.empty()) packet->insert(packet->end(), prefix.begin(), prefix.end());
        return IndexedPackerPacket(std::move(packet), layout, columns, rows, rounding, leading,
                                   uint32_t(index_source), uint32_t(prefix_source), index_count);
    }

    IndexedPackerPacket(IndexedPackerPacket&&) = default;
    IndexedPackerPacket& operator=(IndexedPackerPacket&&) = default;
    IndexedPackerPacket(const IndexedPackerPacket&) = delete;
    IndexedPackerPacket& operator=(const IndexedPackerPacket&) = delete;

    bool Finalize(std::span<const uint16_t> original_indices) {
        return FinalizeBytes({reinterpret_cast<const uint8_t*>(original_indices.data()),
                              original_indices.size_bytes()});
    }

    bool FinalizeBytes(std::span<const uint8_t> original_indices) noexcept {
        if (!packet_ || sealed_ || original_indices.size() != size_t(index_count_) * sizeof(uint16_t))
            return false;
        const uint32_t vertices = first_vertex_ + columns_ * rows_;
        for (size_t offset = 0; offset < original_indices.size(); offset += sizeof(uint16_t)) {
            uint16_t index;
            std::memcpy(&index, original_indices.data() + offset, sizeof(index));
            if (index >= vertices) return false;
        }
        std::memcpy(packet_->data() + index_source_, original_indices.data(), original_indices.size());
        sealed_ = true;
        return true;
    }

    std::shared_ptr<const std::vector<uint8_t>> Packet() const noexcept {
        return sealed_ ? packet_ : nullptr;
    }

    uint32_t IndexSource() const noexcept { return index_source_; }
    uint32_t PrefixSource() const noexcept { return prefix_source_; }
    uint32_t Rounding() const noexcept { return rounding_; }
    uint32_t IndexCount() const noexcept { return index_count_; }

    std::span<const uint8_t> IndexBytes() const noexcept {
        if (!sealed_ || !packet_) return {};
        return std::span(*packet_).subspan(index_source_, size_t(index_count_) * sizeof(uint16_t));
    }

    bool ReadPackedRow(uint32_t vertex, std::span<uint8_t> destination) const noexcept {
        if (!sealed_ || !packet_ || destination.size() != packed_stride_ ||
            vertex >= first_vertex_ + columns_ * rows_) return false;
        if (vertex < first_vertex_) {
            std::memcpy(destination.data(), packet_->data() + prefix_source_ + size_t(vertex) * packed_stride_,
                        destination.size());
        } else {
            const auto row = vertex - first_vertex_;
            Column column;
            std::memcpy(&column, packet_->data() + size_t(row / rows_) * sizeof(Column), sizeof(column));
            const auto* source = packet_->data() + column.source + size_t(row % rows_) * source_stride_;
            indexed_packer_detail::PackRow(destination.data(), source, Encoding());
        }
        return true;
    }

    // Consumed synchronously by the planner. The encoding borrows this packet.
    IndexedPackerGpuInput GpuInput() const noexcept {
        return {columns_, rows_, first_vertex_, rounding_, Encoding()};
    }

    // Materialize omitted packed rows without changing indices, original
    // registers or floating-point flags. Caller owns the guest write.
    bool PackPrefix(std::span<uint8_t> destination, uint32_t count) const noexcept {
        if (!packet_ || count > columns_ * rows_ ||
            uint64_t(count) * packed_stride_ != destination.size()) return false;
        const auto* data = packet_->data();
        const auto layout = Encoding();
        for (uint32_t column = 0; column < columns_ && count; ++column) {
            Column group;
            std::memcpy(&group, data + column * sizeof(group), sizeof(group));
            const uint32_t row_count = std::min(rows_, count);
            const auto* source = data + group.source;
            if (restore_rows_) {
                restore_rows_(destination.data(), source, row_count);
            } else {
                for (uint32_t row = 0; row < row_count; ++row)
                    indexed_packer_detail::PackRow(destination.data() + size_t(row) * packed_stride_,
                                                   source + size_t(row) * source_stride_, layout);
            }
            destination = destination.subspan(size_t(row_count) * packed_stride_);
            count -= row_count;
        }
        return true;
    }

private:
    IndexedPackerPacket(std::shared_ptr<std::vector<uint8_t>> packet, IndexedPackerRows layout,
                        uint32_t columns, uint32_t rows, uint32_t rounding, uint32_t first_vertex,
                        uint32_t index_source, uint32_t prefix_source, uint32_t index_count)
        : packet_(std::move(packet)), source_stride_(layout.source_stride), packed_stride_(layout.packed_stride),
          color_source_(layout.color_source), color_destination_(layout.color_destination),
          word_count_(uint32_t(layout.copied.size())), columns_(columns), rows_(rows), rounding_(rounding),
          first_vertex_(first_vertex), index_source_(index_source), prefix_source_(prefix_source),
          index_count_(index_count), restore_rows_(indexed_packer_detail::MatchFixedRows(layout)) {
        std::copy(layout.copied.begin(), layout.copied.end(), copied_.begin());
    }

    IndexedPackerRows Encoding() const noexcept {
        return {source_stride_, packed_stride_, std::span(copied_).first(word_count_),
                color_source_, color_destination_};
    }

    std::shared_ptr<std::vector<uint8_t>> packet_;
    std::array<IndexedPackerWord, 63> copied_{};
    uint32_t source_stride_, packed_stride_, color_source_, color_destination_, word_count_;
    uint32_t columns_, rows_, rounding_, first_vertex_, index_source_, prefix_source_, index_count_;
    IndexedPackerRowKernel restore_rows_;
    bool sealed_ = false;
};

} // namespace temp_recomp
