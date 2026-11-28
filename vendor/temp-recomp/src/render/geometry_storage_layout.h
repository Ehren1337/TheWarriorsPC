// Extracted from vendor/xbox-xbe-recomp/runtime/gpu/geometry_resource.h.
// The existing license terms for this implementation carry forward.
#pragma once

#include "geometry_index_span.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

template<class Mesh>
struct GeometryStorageData {
    Mesh mesh;
    std::array<std::vector<uint8_t>, 16> buffers;
    std::vector<uint8_t> indices;
};

// Immutable storage offsets, independent of the GPU allocator and vertex
// format decoder. Mesh supplies draw metadata and borrowed source spans.
template<class Mesh, class CpuStorage = GeometryStorageData<Mesh>>
class BasicGeometryStorageLayout {
    Mesh shape_;
    size_t vertex_floats_ = 0, index_words_ = 0;
    size_t vertices_ = 0, indices_ = 0, index_ = 0, bytes_ = 0;
    std::array<size_t, 16> buffers_{}, vertex_alias_{};
    size_t index_alias_ = SIZE_MAX;
    bool index_view_ = false;

    static size_t Alias(const void* data, size_t bytes, const void* base, size_t available) {
        if (!data || !base) return SIZE_MAX;
        const auto at = reinterpret_cast<uintptr_t>(data);
        const auto start = reinterpret_cast<uintptr_t>(base);
        return at >= start && at - start <= available && bytes <= available - (at - start)
            ? size_t(at - start) : SIZE_MAX;
    }

    size_t Add(size_t bytes, size_t align = 16) {
        constexpr size_t limit = 64u << 20;
        if (bytes > limit || bytes_ > limit - (align - 1))
            throw std::length_error("Native geometry resource extent");
        const size_t at = (bytes_ + align - 1) & ~(align - 1);
        if (bytes > limit - at) throw std::length_error("Native geometry resource extent");
        bytes_ = at + bytes;
        return at;
    }

public:
    explicit BasicGeometryStorageLayout(const Mesh& source) {
        if (!source.regs || !source.vertex_count || !source.buffer_count ||
            source.buffer_count > buffers_.size() || (!source.index_count && !source.draw_count) ||
            source.draw_count > source.vertex_count || uint8_t(source.topology) > 2)
            throw std::invalid_argument("Native geometry resource shape");

        shape_.regs = source.regs;
        shape_.vertex_count = source.vertex_count;
        shape_.topology = source.topology;
        shape_.strip = source.strip;
        shape_.pretransformed = source.pretransformed;
        shape_.native_fetch = source.native_fetch;
        shape_.decode = source.decode;
        shape_.elements = source.elements;
        shape_.buffer_count = source.buffer_count;
        shape_.index16 = source.index16;
        shape_.index_count = source.index_count;
        shape_.draw_count = source.draw_count;
        shape_.base_vertex = source.base_vertex;

        if (source.vertices.size() > (64u << 20) / sizeof(float) ||
            source.indices.size() > (64u << 20) / sizeof(uint32_t))
            throw std::length_error("Native geometry resource vectors");
        vertex_floats_ = source.vertices.size();
        index_words_ = source.indices.size();
        vertices_ = Add(vertex_floats_ * sizeof(float));
        indices_ = Add(index_words_ * sizeof(uint32_t), 4);

        for (unsigned n = 0; n < source.buffer_count; ++n) {
            const auto& buffer = source.buffers[n];
            if (!buffer.src || !buffer.bytes)
                throw std::invalid_argument("Native geometry resource buffer");
            shape_.buffers[n] = {nullptr, buffer.bytes, buffer.stride};
            vertex_alias_[n] = Alias(buffer.src, buffer.bytes, source.vertices.data(),
                                     vertex_floats_ * sizeof(float));
            buffers_[n] = vertex_alias_[n] != SIZE_MAX
                ? vertices_ + vertex_alias_[n] : Add(buffer.bytes);
        }
        for (unsigned reg = 0; reg < 16; ++reg) {
            if (!(source.regs >> reg & 1)) continue;
            const auto& element = source.elements[reg];
            if (!element.format || element.buffer >= source.buffer_count ||
                element.offset >= source.buffers[element.buffer].bytes)
                throw std::invalid_argument("Native geometry resource element");
        }

        const size_t index_bytes = size_t(source.index_count) * (source.index16 ? 2u : 4u);
        if (index_bytes && !source.index_src)
            throw std::invalid_argument("Native geometry resource indices");
        index_alias_ = Alias(source.index_src, index_bytes, source.indices.data(),
                             index_words_ * sizeof(uint32_t));
        index_ = index_alias_ != SIZE_MAX ? indices_ + index_alias_ : Add(index_bytes, 4);
        Add(0);
    }

    const Mesh& Shape() const noexcept { return shape_; }
    size_t Bytes() const noexcept { return bytes_; }
    bool Converted() const noexcept { return vertex_floats_ != 0; }
    bool IsIndexView() const noexcept { return index_view_; }
    size_t BufferOffset(unsigned n) const { return buffers_.at(n); }
    size_t IndexOffset() const { return index_; }

    // Index views keep the parent's vertex numbering and storage extent.
    BasicGeometryStorageLayout IndexView(uint32_t first, uint32_t count) const {
        const auto span = SelectGeometryIndexSpan(shape_.index_count, first, count, shape_.index16);
        if (!span) throw std::out_of_range("Native geometry index view");
        auto view = *this;
        view.shape_.index_count = count;
        view.index_ += span->byte_offset;
        if (view.index_alias_ != SIZE_MAX) view.index_alias_ += span->byte_offset;
        view.index_view_ = true;
        return view;
    }

    void Pack(const Mesh& source, std::span<uint8_t> out) const {
        PackBytes<true>(source, out);
    }

    // For newly zero-initialized storage. Only the payload needs to be copied.
    void PackZeroed(const Mesh& source, std::span<uint8_t> out) const {
        PackBytes<false>(source, out);
    }

private:
    template <bool ClearPadding>
    void PackBytes(const Mesh& source, std::span<uint8_t> out) const {
        if (index_view_) throw std::logic_error("Cannot pack a native geometry index view");
        if (out.size() < bytes_ || source.vertices.size() != vertex_floats_ ||
            source.indices.size() != index_words_ || source.buffer_count != shape_.buffer_count)
            throw std::invalid_argument("Native geometry packing extent");

        // Independent ranges were allocated in this same order by Add().
        // Aliases are covered by their backing vectors and are not copied again.
        size_t written_end = 0;
        const auto copy = [&](size_t offset, const void* data, size_t count) {
            if constexpr (ClearPadding) {
                if (offset != written_end)
                    std::memset(out.data() + written_end, 0, offset - written_end);
                written_end = offset + count;
            }
            std::memcpy(out.data() + offset, data, count);
        };
        if (vertex_floats_)
            copy(vertices_, source.vertices.data(), vertex_floats_ * sizeof(float));
        if (index_words_)
            copy(indices_, source.indices.data(), index_words_ * sizeof(uint32_t));
        for (unsigned n = 0; n < source.buffer_count; ++n) {
            const auto& buffer = source.buffers[n];
            if (!buffer.src || buffer.bytes != shape_.buffers[n].bytes ||
                buffer.stride != shape_.buffers[n].stride)
                throw std::invalid_argument("Native geometry packing buffer");
            if (vertex_alias_[n] == SIZE_MAX)
                copy(buffers_[n], buffer.src, buffer.bytes);
            else if (Alias(buffer.src, buffer.bytes, source.vertices.data(),
                           vertex_floats_ * sizeof(float)) != vertex_alias_[n])
                throw std::invalid_argument("Native geometry packing alias");
        }
        if (shape_.index_count && index_alias_ == SIZE_MAX)
            copy(index_, source.index_src, size_t(shape_.index_count) * (shape_.index16 ? 2u : 4u));
        if constexpr (ClearPadding) {
            if (written_end != bytes_)
                std::memset(out.data() + written_end, 0, bytes_ - written_end);
        }
    }

public:
    std::unique_ptr<CpuStorage> Unpack(std::span<const uint8_t> in) const {
        if (in.size() != bytes_) throw std::invalid_argument("Native geometry readback extent");
        auto out = std::make_unique<CpuStorage>();
        auto& mesh = out->mesh;
        mesh = shape_;
        mesh.vertices.resize(vertex_floats_);
        mesh.indices.resize(index_words_);
        if (vertex_floats_)
            std::memcpy(mesh.vertices.data(), in.data() + vertices_, vertex_floats_ * sizeof(float));
        if (index_words_)
            std::memcpy(mesh.indices.data(), in.data() + indices_, index_words_ * sizeof(uint32_t));

        for (unsigned n = 0; n < mesh.buffer_count; ++n) {
            auto& buffer = mesh.buffers[n];
            if (vertex_alias_[n] != SIZE_MAX)
                buffer.src = reinterpret_cast<const uint8_t*>(mesh.vertices.data()) + vertex_alias_[n];
            else {
                out->buffers[n].assign(in.begin() + buffers_[n], in.begin() + buffers_[n] + buffer.bytes);
                buffer.src = out->buffers[n].data();
            }
        }
        const size_t bytes = size_t(mesh.index_count) * (mesh.index16 ? 2u : 4u);
        if (bytes) {
            if (index_alias_ != SIZE_MAX)
                mesh.index_src = reinterpret_cast<const uint8_t*>(mesh.indices.data()) + index_alias_;
            else {
                out->indices.assign(in.begin() + index_, in.begin() + index_ + bytes);
                mesh.index_src = out->indices.data();
            }
        }
        return out;
    }
};

} // namespace temp_recomp
