// Queue and render ownership for immutable typed geometry in existing upload memory.
#pragma once

#include "d3d12_producer_upload_pages.h"
#include <cstdlib>
#include <cstring>
#include <immintrin.h>

namespace temp_recomp {

class QueuedPageGeometry;

class ProducerPageSource {
public:
    struct Offer {
        D3D12ProducerUploadPages* pages = nullptr;
        std::weak_ptr<const int> lifetime;
    };

    virtual ~ProducerPageSource() = default;
    virtual Offer OfferProducerPages() noexcept = 0;
    virtual std::shared_ptr<const GeometryRecord> ReadQueuedPageGeometry(const QueuedPageGeometry&, size_t) = 0;
};

class ProducerGeometryQueue {
public:
    virtual ~ProducerGeometryQueue() = default;
    virtual std::shared_ptr<const GeometryRecord> CaptureBorrowedGeometry(const gpu::Assembled&,
        size_t, std::span<const GeometryRecord::SharedPayload>) = 0;
};

class QueuedGeometryRange {
    D3D12ProducerUploadPages* pages_;
    std::weak_ptr<const int> lifetime_;
    D3D12ProducerUploadPages::Writer writer_;
    D3D12ProducerUploadPages::Ticket ticket_;
    D3D12ProducerUploadPages::Reader reader_;
    bool reading_ = false;

public:
    explicit QueuedGeometryRange(ProducerPageSource::Offer offer) noexcept
        : pages_(offer.pages), lifetime_(std::move(offer.lifetime)) {}
    ~QueuedGeometryRange() {
        if (!Valid()) return;
        if (reading_) pages_->Finish(reader_);
        else if (ticket_.generation) pages_->Cancel(ticket_);
        else pages_->Cancel(writer_);
    }
    QueuedGeometryRange(const QueuedGeometryRange&) = delete;
    QueuedGeometryRange& operator=(const QueuedGeometryRange&) = delete;

    bool Valid() const noexcept { return pages_ && !lifetime_.expired(); }
    bool Acquire(uint32_t minimum) noexcept { return Valid() && pages_->TryAcquire(writer_, minimum, true); }
    std::span<uint8_t> Reserve(uint32_t size, uint32_t& offset) noexcept {
        return writer_.Reserve(size, 16, offset);
    }
    bool Publish() noexcept { return Valid() && pages_->Publish(writer_, ticket_); }

    D3D12_GPU_VIRTUAL_ADDRESS Resolve(uint32_t offset, uint32_t bytes) {
        if (!reading_) {
            if (!Valid() || !pages_->Take(ticket_, reader_))
                throw std::logic_error("Queued geometry reached the renderer before publication");
            reading_ = true;
        }
        const auto address = reader_.Resolve(offset, bytes, 16);
        if (!address) throw std::logic_error("Queued geometry draw exceeded its upload range");
        return address;
    }
    bool Pending() const noexcept { return reader_.Pending(); }
    bool Submitted(uint64_t fence) noexcept { return reader_.Submitted(fence); }
};

// Same UV eligibility as the ordinary D3D12 path. The producer scans original
// readable data before copying, so the renderer never reads mapped upload data.
inline bool TypedUnitCoordinatesForD3D12(const gpu::Assembled& a) {
    constexpr float low = -1e-4f, high = 1.0001f;
    if (a.native_fetch || !a.vertices.empty() || !a.vertex_count || a.vertex_count > 4096) return false;
    bool any = false;
    for (unsigned r = 0; r < 16; ++r) {
        const auto& e = a.elements[r];
        if (!(a.regs >> r & 1) || e.format != DXGI_FORMAT_R32G32_FLOAT) continue;
        const auto& vb = a.buffers[e.buffer];
        if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes) return false;
        for (uint32_t v = 0; v < a.vertex_count; ++v) {
            float uv[2];
            std::memcpy(uv, vb.src + size_t(v) * vb.stride + e.offset, sizeof(uv));
            if (!(uv[0] >= low && uv[0] <= high && uv[1] >= low && uv[1] <= high)) return false;
        }
        any = true;
    }
    return any;
}

class QueuedPageGeometry final : public GeometryResource {
    ProducerPageSource* renderer_;
    std::shared_ptr<QueuedGeometryRange> range_;
    GeometryStorageLayout layout_;
    uint32_t offset_;
    bool unit_;
public:
    QueuedPageGeometry(ProducerPageSource& renderer, std::shared_ptr<QueuedGeometryRange> range,
                       GeometryStorageLayout layout, uint32_t offset, bool unit)
        : renderer_(&renderer), range_(std::move(range)), layout_(std::move(layout)),
          offset_(offset), unit_(unit) {}

    bool Valid() const noexcept override { return range_->Valid(); }
    const GeometryStorageLayout& Storage() const noexcept override { return layout_; }
    size_t MetadataBytes() const noexcept override { return sizeof(*this); }
    size_t ProducerBytes() const noexcept override { return layout_.Bytes(); }
    bool UnitCoordinates() const noexcept override { return unit_; }
    std::shared_ptr<const GeometryRecord> Readback(size_t limit) const override {
        if (!Valid()) throw std::logic_error("Queued geometry outlived its upload owner");
        return renderer_->ReadQueuedPageGeometry(*this, limit);
    }
    const std::shared_ptr<QueuedGeometryRange>& Range() const noexcept { return range_; }
    uint32_t Offset() const noexcept { return offset_; }
    bool BelongsTo(const ProducerPageSource& source) const noexcept { return renderer_ == &source; }
};

inline uint32_t QueuedSingleStreamBytes(const gpu::Assembled& mesh) noexcept {
    if (mesh.native_fetch || mesh.upload_resource || mesh.buffer_count != 1 || !mesh.buffers[0].src ||
        !mesh.buffers[0].bytes || mesh.buffers[0].bytes > 32768 || !mesh.vertices.empty() ||
        !mesh.indices.empty() || mesh.gathered.AllocatedSlots() || (mesh.index_count && !mesh.index_src))
        return 0;
    const uint64_t index = uint64_t(mesh.index_count) * (mesh.index16 ? 2u : 4u);
    const uint64_t bytes = (((uint64_t(mesh.buffers[0].bytes) + 3) & ~uint64_t(3)) + index + 15) & ~uint64_t(15);
    return bytes <= 65536 ? uint32_t(bytes) : 0;
}

inline bool QueuedUvWithinStride(const gpu::Assembled& mesh) noexcept {
    const auto stride = mesh.buffers[0].stride;
    for (unsigned active=mesh.regs; active; active&=active-1) {
        const auto& element = mesh.elements[std::countr_zero(active)];
        if (element.format == DXGI_FORMAT_R32G32_FLOAT &&
            (stride < sizeof(float)*2 || element.offset > stride - sizeof(float)*2))
            return false;
    }
    return true;
}

// The asynchronous path uses the existing inline geometry allocation so the
// packet and its dependency record share one queue-owned allocation.
inline std::shared_ptr<const GeometryRecord> TryCaptureQueuedPage(ProducerPageSource& renderer,
        const std::shared_ptr<QueuedGeometryRange>& range, const gpu::Assembled& mesh,
        uint32_t size, size_t texture_bytes, std::span<const GeometryRecord::SharedPayload> payload) {
    uint32_t offset = 0;
    auto target = range->Reserve(size, offset);
    if (target.empty() || !QueuedUvWithinStride(mesh)) return {};
    GeometryStorageLayout layout(mesh);
    if (layout.Bytes() != size) throw std::logic_error("Queued geometry extent differs from its checked layout");
    const auto fp = _mm_getcsr();
    _mm_setcsr(fp | 0x1f80u);
    const bool unit = TypedUnitCoordinatesForD3D12(mesh);
    _mm_setcsr(fp);
    layout.Pack(mesh, target);
    return GeometryRecord::CaptureInlineResource<QueuedPageGeometry>(
        (8u << 20) + texture_bytes, texture_bytes, payload, renderer, range, std::move(layout), offset, unit);
}

} // namespace temp_recomp
