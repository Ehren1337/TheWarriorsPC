// Immutable native geometry resource and pointer-free storage description.
#pragma once
#include "input.h"
#include "../geometry_storage_layout.h"
#include "../geometry_retention_budget.h"
#include "vertex_fetch.h"
#include <atomic>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <exception>
#include <utility>
#include <vector>
namespace temp_recomp {
class GeometryRecord;

struct GeometryCpuStorage {gpu::Assembled mesh;std::array<std::vector<uint8_t>,16>buffers;std::vector<uint8_t>indices;};
// Adapt Xbox vertex fetch validation to the shared packing layout.
class GeometryStorageLayout : public BasicGeometryStorageLayout<gpu::Assembled, GeometryCpuStorage> {
    using Layout = BasicGeometryStorageLayout<gpu::Assembled, GeometryCpuStorage>;
    explicit GeometryStorageLayout(Layout layout) : Layout(std::move(layout)) {}
public:
    explicit GeometryStorageLayout(const gpu::Assembled& source) : Layout(source) {
        ValidateNativeVertexFetch(source);
    }
    GeometryStorageLayout IndexView(uint32_t first, uint32_t count) const {
        return GeometryStorageLayout(Layout::IndexView(first, count));
    }
};
class GeometryResource {
public:
    virtual ~GeometryResource()=default;
    virtual bool Valid()const noexcept=0;
    virtual const GeometryStorageLayout&Storage()const noexcept=0;
    virtual size_t MetadataBytes()const noexcept=0;
    // Producer uploads participate in queue admission just like CPU snapshots.
    virtual size_t ProducerBytes()const noexcept{return 0;}
    // Nonblocking allocation metadata only;never submit,wait or drain here.
    virtual GeometryBacking ProducerBacking()const{return{};}
    // An index view may own the same exact upload slice as other views. The
    // byte price here is for that slice, independently of its backing arena.
    virtual GeometryBacking SharedProducerSlice() const noexcept { return {}; }
    virtual bool UnitCoordinates()const noexcept=0;
    // Backends that support index views return an immutable resource with the
    // same storage owner. An empty result leaves selection to the caller.
    virtual std::shared_ptr<const GeometryResource> IndexView(uint32_t, uint32_t) const { return {}; }
    // Optional combined allocation for a draw with an owned source resource.
    virtual std::shared_ptr<const GeometryRecord> CaptureIndexRecord(
        const std::shared_ptr<const GeometryResource>&,uint32_t,uint32_t,size_t,size_t,
        std::span<const GeometryBacking>) const { return {}; }
    virtual std::shared_ptr<const GeometryRecord>Readback(size_t limit)const=0;
};
// Write once into GPU-visible owned storage. Seal revokes writable access;
// the resulting version is retained through actual GPU completion.
class GeometryUpload {
public:
    virtual ~GeometryUpload()=default;
    virtual std::span<uint8_t> Buffer(unsigned)=0;
    // Native typed-input hint only;allocation/filling must never read GPU memory.
    virtual void SetUnitCoordinates(bool){throw std::logic_error("Native geometry upload cannot retain coordinate metadata");}
    virtual std::shared_ptr<const GeometryResource> Seal()=0;
};
class GeometryPublication {
    mutable std::atomic<std::weak_ptr<const GeometryResource>>resource_;
public:
    std::shared_ptr<const GeometryResource>Resource()const{return resource_.load(std::memory_order_acquire).lock();}
    void Publish(std::shared_ptr<const GeometryResource>resource)const{resource_.store(std::move(resource),std::memory_order_release);}
};
}
