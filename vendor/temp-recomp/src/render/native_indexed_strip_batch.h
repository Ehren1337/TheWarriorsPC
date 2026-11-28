// Compose immutable, ordered triangle strips for a renderer with 16-bit restart.
#pragma once

#include "compact_vertex_streams.h"
#include <cstddef>
#include <new>
#include <span>
#include <type_traits>
#include <vector>
#include <memory>
#include <utility>
#include <emmintrin.h>

namespace temp_recomp {

template<class Record>
class NativeIndexedStripBatch {
public:
    static constexpr unsigned Minimum = 32;
    static constexpr unsigned MaxStrips = 1024;
    static constexpr uint32_t MaxRows = UINT16_MAX;
    static constexpr uint32_t MaxIndices = 262144;
    static constexpr size_t UploadLimit = 4u << 20;
    static constexpr size_t RetainedLimit = 4u << 20;

    using Owner = std::shared_ptr<const Record>;
    using Mesh = std::remove_cvref_t<decltype(std::declval<const Record&>().View())>;

    struct Layout {
        std::array<uint16_t, 16> strides{};
        std::array<uint32_t, 16> source_strides{};
        uint32_t streams = 0;
        uint32_t row_bytes = 0;
    };

    struct UploadLayout {
        std::array<size_t, 16> vertex_offsets{};
        size_t index_offset = 0;
        size_t size = 0;
    };

    static bool SequentialQuad(const Mesh& mesh) noexcept {
        return !mesh.index_count && mesh.vertex_count == 4 &&
            mesh.draw_count == 4 && mesh.buffer_count == 1;
    }

    static bool Eligible(const Mesh& mesh) noexcept {
        return mesh.topology == decltype(mesh.topology)::Triangles && mesh.strip &&
            mesh.regs && !mesh.native_fetch &&
            (SequentialQuad(mesh) || (mesh.index16 && mesh.index_src &&
                mesh.index_count >= 3 && mesh.index_count <= MaxIndices)) &&
            mesh.vertex_count && mesh.vertex_count <= MaxRows &&
            mesh.buffer_count && mesh.buffer_count <= 16;
    }

    static bool Describe(const Mesh& mesh, bool compact, Layout& layout) noexcept {
        return Describe(mesh, VertexStreamPrefixes(mesh), compact, layout);
    }

    static bool Describe(const Mesh& mesh, const std::array<uint16_t, 16>& extents,
                         bool compact, Layout& layout) noexcept {
        if (!Eligible(mesh)) return false;
        layout.streams = mesh.buffer_count;
        layout.row_bytes = 0;
        for (unsigned n = 0; n < layout.streams; ++n) {
            const auto& buffer = mesh.buffers[n];
            if (!buffer.src || !extents[n] || extents[n] > buffer.stride ||
                buffer.stride > UINT16_MAX || uint64_t(buffer.stride) * mesh.vertex_count != buffer.bytes)
                return false;
            layout.source_strides[n] = buffer.stride;
            layout.strides[n] = static_cast<uint16_t>(
                compact && CanCompactVertexStream(buffer, mesh.vertex_count, extents[n])
                    ? extents[n] : buffer.stride);
            layout.row_bytes += layout.strides[n];
        }
        return true;
    }

    // Capacity refusal leaves this batch intact. The caller proves the index
    // bounds against the retained owners before writing a merged draw.
    bool Append(const Owner& geometry, const Layout& layout) noexcept {
        if (!geometry || !layout.streams || layout.streams > layout.strides.size()) return false;
        const auto& mesh = geometry->View();
        const auto strip_indices = SequentialQuad(mesh) ? 4u : mesh.index_count;
        const auto retained = geometry->QueuePrivateBytes();
        if (!strip_indices || strip_indices > MaxIndices || retained > RetainedLimit - retained_ ||
            entries_.size() == MaxStrips || mesh.vertex_count > MaxRows - rows_ ||
            strip_indices + !entries_.empty() > MaxIndices - indices_)
            return false;
        size_t shared_charge = 0;
        const auto shared = geometry->SharedPayloads();
        if (!entries_.empty()) {
            if (layout.streams != layout_.streams) return false;
            for (unsigned n = 0; n < layout.streams; ++n)
                if (layout.strides[n] != layout_.strides[n] ||
                    layout.source_strides[n] != layout_.source_strides[n])
                    return false;
            // A run may extend the lifetime of the same bound image owners,
            // but cannot accumulate distinct producer allocations.
            const auto original = entries_.front()->SharedPayloads();
            if (shared.size() != original.size()) return false;
            for (size_t n = 0; n < shared.size(); ++n)
                if (shared[n].bytes != original[n].bytes ||
                    shared[n].owner.owner_before(original[n].owner) ||
                    original[n].owner.owner_before(shared[n].owner))
                    return false;
        } else {
            for (const auto& payload : shared) {
                if (payload.bytes > RetainedLimit - retained - shared_charge) return false;
                shared_charge += payload.bytes;
            }
        }
        const uint32_t combined_rows = rows_ + mesh.vertex_count;
        const uint32_t combined_indices = indices_ + strip_indices + !entries_.empty();
        const uint64_t bytes = uint64_t(layout.row_bytes) * combined_rows +
            uint64_t(combined_indices) * 2 + 15 * (layout.streams - 1) + 3;
        if (bytes > UploadLimit) return false;
        // Reserve only on first admission. With capacity fixed, taking a
        // reference cannot allocate or fail halfway through updating the plan.
        if (!entries_.capacity()) {
            try { entries_.reserve(MaxStrips); }
            catch (const std::bad_alloc&) { return false; }
        }
        if (entries_.empty()) layout_ = layout;
        entries_.push_back(geometry);
        rows_ = combined_rows;
        indices_ = combined_indices;
        retained_ += retained + shared_charge;
        return true;
    }

    bool Empty() const noexcept { return entries_.empty(); }
    size_t Size() const noexcept { return entries_.size(); }
    uint32_t Rows() const noexcept { return rows_; }
    uint32_t Indices() const noexcept { return indices_; }
    const Layout& Streams() const noexcept { return layout_; }
    UploadLayout Upload() const noexcept { return MakeUploadLayout(layout_, rows_, indices_); }
    const std::vector<Owner>& Entries() const noexcept { return entries_; }

    void Clear() noexcept {
        entries_.clear();
        rows_ = indices_ = 0;
        retained_ = 0;
    }

    // Emits each original strip in order. A cut resets winding parity, and
    // checked index bounds reserve 0xffff exclusively for separators.
    void Write(uint8_t* destination, const UploadLayout& upload) const noexcept {
        uint32_t row_offset = 0;
        auto* indices = reinterpret_cast<uint16_t*>(destination + upload.index_offset);
        for (const auto& owner : entries_) {
            const auto& mesh = owner->View();
            for (unsigned n = 0; n < layout_.streams; ++n) {
                const auto& input = mesh.buffers[n];
                auto* row = destination + upload.vertex_offsets[n] + size_t(layout_.strides[n]) * row_offset;
                if (layout_.strides[n] == input.stride) std::memcpy(row, input.src, input.bytes);
                else CopyVertexStreamPrefix(row, input, mesh.vertex_count, layout_.strides[n]);
            }
            if (row_offset) *indices++ = UINT16_MAX;
            if (SequentialQuad(mesh)) {
                // DrawInstanced starts at vertex zero for each original quad.
                for (uint32_t n = 0; n < 4; ++n)
                    *indices++ = static_cast<uint16_t>(row_offset + n);
            } else {
                Rebase(indices, mesh.index_src, mesh.index_count, int32_t(row_offset) + mesh.base_vertex);
                indices += mesh.index_count;
            }
            row_offset += mesh.vertex_count;
        }
    }

private:
    static UploadLayout MakeUploadLayout(const Layout& layout, uint32_t rows, uint32_t indices) noexcept {
        UploadLayout result;
        size_t bytes = 0;
        for (unsigned n = 0; n < layout.streams; ++n) {
            bytes = (bytes + 15) & ~size_t(15);
            result.vertex_offsets[n] = bytes;
            bytes += size_t(layout.strides[n]) * rows;
        }
        result.index_offset = (bytes + 3) & ~size_t(3);
        result.size = result.index_offset + size_t(indices) * 2;
        return result;
    }

    static void Rebase(uint16_t* out, const void* source, uint32_t count, int32_t shift) noexcept {
        const auto* in = static_cast<const uint8_t*>(source);
        const auto add = _mm_set1_epi16(static_cast<uint16_t>(shift));
        uint32_t n = 0;
        for (; count - n >= 8; n += 8) {
            const auto values = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + n * 2));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + n), _mm_add_epi16(values, add));
        }
        for (; n < count; ++n) {
            uint16_t value;
            std::memcpy(&value, in + n * 2, sizeof(value));
            out[n] = static_cast<uint16_t>(uint32_t(value) + uint32_t(shift));
        }
    }

    std::vector<Owner> entries_;
    Layout layout_{};
    uint32_t rows_ = 0, indices_ = 0;
    size_t retained_ = 0;
};

} // namespace temp_recomp

