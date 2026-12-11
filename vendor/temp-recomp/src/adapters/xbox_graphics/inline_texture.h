/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from the project's runtime/xdk/inline_texture.h.
#pragma once
#include "../xbox_image_source.h"
#include "../../render/xbox_encoded_texture_extent.h"
#include "../../render/native_sampler.h"
#include "../../render/snapshot_storage.h"
#include "simple_state.h"
#include "inline_texture_method.h"
#include "inline_bump_environment.h"
#include <bit>
#include <cstdlib>
#include <optional>
#include <type_traits>
#include "../../profiling/native_trace.h"
#include "../../runtime/core/host_memory_writes.h"
#include "../../render/source_graphics_traffic.h"
#include "../../render/immutable_palette_colours.h"
#include "../../render/guest_image_backing.h"
#include "../../render/texture_owner_footprint.h"
namespace xdk {
inline bool TraceInlineTextureReuse(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_TEXTURE_REUSE");
        if(!v||!std::strcmp(v,"0"))return false;
        if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_TRACE_TEXTURE_REUSE must be 0 or 1");}();
    return enabled;
}
inline bool NativeImageReuseEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_IMAGE_REUSE");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_IMAGE_REUSE must be 0 or 1");}();return enabled;
}
inline bool NativePaletteImageReuseEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_PALETTE_IMAGE_REUSE");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_PALETTE_IMAGE_REUSE must be 0 or 1");}();return enabled;
}
inline bool PromoteBoundImageEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_PROMOTE_BOUND_IMAGE");
        if(v&&!std::strcmp(v,"0"))return false;if(!v||!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_PROMOTE_BOUND_IMAGE must be 0 or 1");}();return enabled;
}
class InlinePaletteRecord final : public gpu::PaletteVersion {
    friend class InlineTextureBindings;
    struct SharePayload {};
public:
    InlinePaletteRecord(uint32_t identity, std::span<const uint32_t> colours)
        : PaletteVersion(identity, colours) {}
    InlinePaletteRecord(SharePayload, uint32_t identity, std::shared_ptr<const InlinePaletteRecord> owner)
        : PaletteVersion(identity, std::move(owner)) {}
};
class InlineTextureRecord;
struct ObserveInlineAllocation {
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime>
    operator()(uint32_t address, std::span<const uint8_t> bytes) const {
        const auto observer = temp_recomp::physical_allocation_observer.load(std::memory_order_acquire);
        return observer ? observer(address, bytes.data(), bytes.size()) : nullptr;
    }
};
struct InlineImageResidency {
    gpu::ImageView shape;size_t source_bytes=0;
    std::shared_ptr<const temp_recomp::SourceVersionProof>proof;
    std::shared_ptr<const InlinePaletteRecord>palette;
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> allocation;
    std::atomic<bool>confirmed{false};
    std::atomic<std::weak_ptr<const gpu::ImageResource>>resource;
    std::weak_ptr<const InlineTextureRecord>latest;
};
// Encoded source bytes, decoded by the existing image reader. Keeps source
// identity for native target aliases; never substitutes CPU bytes for a GPU target.
class InlineTextureRecord final {
    gpu::ImageView view_;
    gpu::SnapshotStorage bytes_;
    mutable std::shared_ptr<const temp_recomp::ByteObservation>observation_;
    class SnapshotDecoder final:public gpu::ImageReader,public temp_recomp::EncodedImageReader {
        NativeImageSource decoder_;
    public:
        gpu::ImageSignature Signature(const gpu::ImageView&v)const override{
            // Snapshots own all encoded bytes. A new owner/revision alone does
            // not mean new pixels; hash the entire payload, never a sample or
            // the current guest dirty epoch. Layout/palette are checked outside.
            return {gpu::HashImageContent(v.bytes.data(),v.bytes.size()),v.bytes.size(),true};
        }
        bool Level(const gpu::ImageView&v,uint32_t f,uint32_t l,const uint32_t*p,bool direct,
                   std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed)const override{
            return decoder_.Level(v,f,l,p,direct,scratch,rows,borrowed);
        }
        bool EncodedLevel(const gpu::ImageView&v,uint32_t f,uint32_t l,const uint32_t*p,temp_recomp::GpuImageInput&out)const override{return decoder_.EncodedLevel(v,f,l,p,out);}
        std::string Debug(const gpu::ImageView&v,bool&zero)const override{return decoder_.Debug(v,zero);}
    };
    static inline SnapshotDecoder decoder_;
    std::shared_ptr<InlineImageResidency>residency_;
    // A hint never extends a palette's lifetime. Existing stage/queued owners
    // retain its immutable bytes; an expired/mismatched hint uses ordinary reads.
    std::weak_ptr<const gpu::PaletteVersion>palette_hint_;
    std::shared_ptr<const gpu::ImageResource>resource_;
    size_t source_bytes_=0;
    mutable std::atomic<uint8_t>observed_bindings_{0};
    void ObserveBinding(gpu::ImageBindingUse use)const noexcept{
        if(!TraceInlineTextureReuse()||resource_)return;
        using M=temp_recomp::SourceGraphicsMetric;
        M count,bytes;
        switch(use){
        case gpu::ImageBindingUse::Texture:count=M::TextureSnapshotTextureRecords;bytes=M::TextureSnapshotTextureBytes;break;
        case gpu::ImageBindingUse::Target:count=M::TextureSnapshotTargetRecords;bytes=M::TextureSnapshotTargetBytes;break;
        case gpu::ImageBindingUse::TargetUpload:count=M::TextureSnapshotTargetUploads;bytes=M::TextureSnapshotTargetUploadBytes;break;
        default:return;
        }
        const auto bit=uint8_t(use),prior=observed_bindings_.fetch_or(bit,std::memory_order_relaxed);
        if(prior&bit)return;
        temp_recomp::RecordSourceGraphics(count);temp_recomp::RecordSourceGraphics(bytes,source_bytes_);
        if((bit&3)&&((prior|bit)&3)==3){
            temp_recomp::RecordSourceGraphics(M::TextureSnapshotMixedUses);
            temp_recomp::RecordSourceGraphics(M::TextureSnapshotMixedBytes,source_bytes_);
        }
    }
    class ResidentDecoder final:public gpu::ImageReader,public temp_recomp::EncodedImageReader,
                                public temp_recomp::GuestImageBacking {
        const InlineTextureRecord&owner_;
    public:
        explicit ResidentDecoder(const InlineTextureRecord&owner):owner_(owner){}
        void ObserveBinding(gpu::ImageBindingUse use)const noexcept override{owner_.ObserveBinding(use);}
        uintptr_t LayoutIdentity()const noexcept override{return reinterpret_cast<uintptr_t>(&decoder_);}
        bool WantsResource()const noexcept override{return owner_.residency_&&owner_.residency_->confirmed.load(std::memory_order_acquire);}
        std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> AllocationLifetime() const noexcept override {
            return owner_.residency_ ? owner_.residency_->allocation : nullptr;
        }
        std::shared_ptr<const gpu::PaletteVersion>ResourcePalette()const override{return owner_.residency_?owner_.residency_->palette:owner_.palette_hint_.lock();}
        std::shared_ptr<const gpu::ImageResource>Resource()const override{return owner_.resource_;}
        BorrowedBinding BorrowResourceBinding() const noexcept override {
            if (!owner_.resource_) return {};
            // A GPU-only record owns an immutable resource and the metadata
            // with its original palette. PublishResource only updates the
            // weak reuse lookup, leaving these two owners intact.
            return {owner_.resource_.get(), owner_.residency_->palette.get()};
        }
        void PublishResource(std::shared_ptr<const gpu::ImageResource>resource)const override{
            if(WantsResource())owner_.residency_->resource.store(resource,std::memory_order_release);
        }
        gpu::ImageSignature Signature(const gpu::ImageView&v)const override{return owner_.resource_?owner_.resource_->Signature():decoder_.Signature(v);}
        bool Level(const gpu::ImageView&v,uint32_t face,uint32_t level,const uint32_t*palette,bool direct,std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed)const override{
            return owner_.resource_?owner_.resource_->Level(face,level,scratch,rows,borrowed):decoder_.Level(v,face,level,palette,direct,scratch,rows,borrowed);
        }
        bool EncodedLevel(const gpu::ImageView&v,uint32_t f,uint32_t l,const uint32_t*p,temp_recomp::GpuImageInput&out)const override{return !owner_.resource_&&decoder_.EncodedLevel(v,f,l,p,out);}
        std::string Debug(const gpu::ImageView&v,bool&zero)const override{
            if(owner_.resource_){zero=false;return "immutable native GPU image";}return decoder_.Debug(v,zero);
        }
    }resident_decoder_{*this};

    static gpu::SnapshotStorage SnapshotBytes(std::span<const uint8_t>bytes,
                                              const gpu::SnapshotStoragePool::Allocation& allocation,
                                              bool palette){
        TEMP_XBE_ZONE("Native texture snapshot allocation/copy");
        // Guaranteed prvalue elision: construct the member's existing storage.
        const bool exact=palette&&allocation&&bytes.size()>=32768&&bytes.size()<=384*1024;
        return gpu::SnapshotStorage(bytes,allocation,exact);
    }
public:
    InlineTextureRecord(gpu::ImageView view,std::span<const uint8_t> bytes,uint64_t revision,
                        std::shared_ptr<const InlinePaletteRecord>palette={},
                        const gpu::SnapshotStoragePool::Allocation& allocation={}):
        view_(view),bytes_(SnapshotBytes(bytes,allocation,(view.description.flags&gpu::ImagePalette)!=0)),palette_hint_(gpu::ImmutablePaletteHashEnabled()?palette:std::shared_ptr<const InlinePaletteRecord>{}){
        view_.bytes=bytes_;view_.reader=&decoder_;view_.resource=0;view_.revision=revision;source_bytes_=bytes.size();
        if(NativeImageReuseEnabled()&&(!(view.description.flags&gpu::ImagePalette)||(NativePaletteImageReuseEnabled()&&palette))){
            residency_=std::make_shared<InlineImageResidency>();residency_->shape=view_;residency_->shape.bytes={};residency_->shape.reader=nullptr;residency_->source_bytes=source_bytes_;residency_->palette=std::move(palette);view_.reader=&resident_decoder_;
        }
        // Reuse the existing owner-aware decoder for complete diagnostic coverage,
        // including palette snapshots. Its layout/signature/level paths are identical.
        if(TraceInlineTextureReuse())view_.reader=&resident_decoder_;
        if(palette&&gpu::ImmutablePaletteHashEnabled())view_.reader=&resident_decoder_;
    }
    InlineTextureRecord(std::shared_ptr<InlineImageResidency>residency,std::shared_ptr<const gpu::ImageResource>resource):
        residency_(std::move(residency)),resource_(std::move(resource)){
        if(!residency_||!resource_||!residency_->proof||!residency_->confirmed.load(std::memory_order_acquire))throw std::invalid_argument("Missing native image source version");
        view_=residency_->shape;source_bytes_=residency_->source_bytes;view_.bytes={};view_.reader=&resident_decoder_;
    }
    // Certify the very read that creates this immutable snapshot. Waiting for
    // a second matching use misses images whose CPU owner expires first. The
    // existing host-write service issues no proof for unknown or racing bytes.
    template<class Observe = ObserveInlineAllocation>
    static std::shared_ptr<const InlineTextureRecord> Capture(gpu::ImageView view,std::span<const uint8_t>bytes,uint64_t revision,
        std::shared_ptr<const InlinePaletteRecord>palette={}, const Observe& observe={}){
        if(!NativeImageReuseEnabled()||((view.description.flags&gpu::ImagePalette)&&(!NativePaletteImageReuseEnabled()||!palette)))
            return std::make_shared<const InlineTextureRecord>(view,bytes,revision,palette);
        auto allocation = observe(view.identity, bytes);
        if (allocation && allocation->Released()) allocation.reset();
        std::shared_ptr<InlineTextureRecord> owner;
        auto proof=temp_recomp::CaptureHostSourceVersion(bytes.data(),bytes.size(),[&]{
            owner=std::make_shared<InlineTextureRecord>(view,bytes,revision,palette,allocation);
        });
        if (owner->residency_) {
            // The backing lease identifies the guest allocation even when a
            // hot source page prevents certification of its captured bytes.
            if (allocation && !allocation->Released()) {
                if (proof) owner->bytes_.RememberProvenSource({bytes.data(), allocation, proof});
                owner->residency_->allocation = std::move(allocation);
            }
            if (proof) {
                owner->residency_->proof=std::move(proof);
                owner->residency_->confirmed.store(true,std::memory_order_release);
            }
        }
        return owner;
    }
    InlineTextureRecord(const InlineTextureRecord&)=delete;
    InlineTextureRecord&operator=(const InlineTextureRecord&)=delete;
    InlineTextureRecord(InlineTextureRecord&&)=delete;
    InlineTextureRecord&operator=(InlineTextureRecord&&)=delete;
    const gpu::ImageView& View()const{return view_;}
    const auto&Residency()const noexcept{return residency_;}
    std::shared_ptr<const InlinePaletteRecord>Palette()const noexcept{return residency_?residency_->palette:nullptr;}
    bool GpuOnly()const noexcept{return bool(resource_);}
    size_t CopiedBytes() const noexcept { return bytes_.ContentsReused() ? 0 : bytes_.size(); }
    size_t RetainedBytes()const noexcept{return resource_?sizeof(*this)+sizeof(InlineImageResidency)+residency_->proof->MetadataBytes()+(residency_->palette?residency_->palette->Bytes():0):bytes_.size();}

    bool Matches(const gpu::ImageView&v,std::span<const uint8_t>bytes,const std::shared_ptr<const InlinePaletteRecord>&palette={})const{
        if(view_.identity!=v.identity||view_.description!=v.description||view_.layout_token!=v.layout_token||
           source_bytes_!=bytes.size())return false;
        if(residency_&&residency_->palette&&(!palette||!residency_->palette->Matches(palette->View())))return false;
        if (residency_ && residency_->allocation && residency_->allocation->Released()) return false;
        TEMP_XBE_ZONE("Native inline image byte comparison");
        if(residency_&&residency_->proof&&residency_->proof->Unchanged(bytes.data(),bytes.size()))return true;
        if(resource_)return false;
        const bool matched=temp_recomp::CompareHostBytes(bytes_.data(),bytes.data(),bytes.size(),observation_);
        if(matched&&residency_&&!residency_->proof){
            if(auto proof=temp_recomp::DetachHostComparison(observation_,bytes.data(),bytes.size())){
                residency_->proof=std::move(proof);residency_->confirmed.store(true,std::memory_order_release);
            }
        }
        return matched;
    }
    // Decoder identity is stable across snapshots and stages. Payload changes
    // use revision; a different owner is not a different GPU resource layout.
};

struct InlineTextureOwners {
    std::array<std::shared_ptr<const InlineTextureRecord>,4>images;
    std::array<std::shared_ptr<const InlinePaletteRecord>,4>palettes;
    size_t bytes=0;
};
class InlineTextureBindings {
    // Borrow existing immutable owners while validating a capture. Only a
    // replacement needs another strong reference before the final commit.
    // This object stays local: its view may point into the owning bindings.
    template<class Record> class StagedOwner final {
        using Pointer=std::shared_ptr<const Record>;
        Pointer replacement_;
        const Pointer* view_;
    public:
        explicit StagedOwner(const Pointer&owner)noexcept:view_(&owner){}
        StagedOwner(const StagedOwner&)=delete;
        StagedOwner&operator=(const StagedOwner&)=delete;
        operator const Pointer&()const noexcept{return *view_;}
        explicit operator bool()const noexcept{return bool(*view_);}
        const Record*operator->()const noexcept{return view_->get();}
        StagedOwner&operator=(Pointer owner)noexcept{
            replacement_=std::move(owner);view_=&replacement_;return *this;
        }
        void reset()noexcept{*this=Pointer{};}
        void Commit(Pointer&destination)noexcept{
            if(view_==&replacement_)destination=std::move(replacement_);
        }
    };
    uint8_t images_=0,palettes_=0,controls_=0;
    static constexpr uint32_t kControlAlphaKill = 1u << 2;
    uint8_t alpha_kill_written_ = 0;
    uint8_t alpha_kill_enabled_ = 0;
    std::array<uint16_t,4>sampler_{};
    InlineBumpEnvironment bump_;
    std::array<std::shared_ptr<const InlineTextureRecord>,4>cache_;
    std::array<std::shared_ptr<const InlinePaletteRecord>,4>palette_cache_;
    std::unique_ptr<temp_recomp::PalettePayloadLookup<InlinePaletteRecord>> palette_colours_;
    uint64_t revision_=0;
    std::shared_ptr<const InlinePaletteRecord> CapturePalettePayload(
        uint32_t identity, std::span<const uint32_t> colours) {
        if (!palette_colours_)
            palette_colours_ = std::make_unique<temp_recomp::PalettePayloadLookup<InlinePaletteRecord>>();

        // The sampled key only selects a candidate. A hit still verifies all
        // bytes, including entries between samples and the exact colour count.
        const auto n = colours.size();
        const uint64_t ends = (uint64_t(colours.front()) << 32) | colours.back();
        const uint64_t middle = (uint64_t(colours[n / 4]) << 32) | colours[n / 2];
        const uint64_t key = (ends ^ std::rotl(middle, 29) ^ n) * 11400714819323198485ull;
        if (auto backing = palette_colours_->Find(colours, key))
            return std::make_shared<const InlinePaletteRecord>(InlinePaletteRecord::SharePayload{}, identity, std::move(backing));
        auto owner = std::make_shared<const InlinePaletteRecord>(identity, colours);
        palette_colours_->Remember(key, owner);
        return owner;
    }
    // Lookup only: queued image metadata never extends encoded pixels' lifetime.
    struct QueuedImage {uint32_t identity=0;std::weak_ptr<const InlineTextureRecord> owner;};
    // Weak metadata only. A larger lookup cannot keep image pixels alive.
    std::array<QueuedImage,256> queued_images_{};
    using ResidentImage = std::shared_ptr<InlineImageResidency>;
    using ResidentSetEntries = std::array<ResidentImage, 2>;
    std::unique_ptr<ResidentSetEntries[]> resident_images_;
    unsigned resident_set_shift_ = 0;

    void InitializeResidentImages() {
        const char* wide = std::getenv("TEMP_RECOMP_WIDE_NATIVE_IMAGE_RESIDENCY");
        if (wide && std::strcmp(wide, "0") && std::strcmp(wide, "1"))
            throw std::invalid_argument("TEMP_RECOMP_WIDE_NATIVE_IMAGE_RESIDENCY must be 0 or 1");
        const unsigned set_bits = wide && *wide == '1' ? 9 : 7;
        resident_images_ = std::make_unique<ResidentSetEntries[]>(size_t{1} << set_bits);
        resident_set_shift_ = 64 - set_bits;
    }

    size_t ResidentSet(uint32_t identity) const {
        return (uint64_t(identity) * 11400714819323198485ull) >> resident_set_shift_;
    }
    std::shared_ptr<const InlineTextureRecord> ResidentImageFor(const gpu::ImageView&view,std::span<const uint8_t>bytes,bool census,const std::shared_ptr<const InlinePaletteRecord>&palette={},std::shared_ptr<InlineImageResidency>meta={}){
        using Metric=temp_recomp::SourceGraphicsMetric;
        if(census)temp_recomp::RecordSourceGraphics(Metric::TextureResidentLookups);
        const auto miss=[&](Metric reason){if(census)temp_recomp::RecordSourceGraphics(reason);return std::shared_ptr<const InlineTextureRecord>{};};
        const auto hit = [&](std::shared_ptr<const InlineTextureRecord> owner) {
            if (census) {
                temp_recomp::RecordSourceGraphics(Metric::TextureResidentHits);
                if (view.description.flags & gpu::ImagePalette)
                    temp_recomp::RecordSourceGraphics(Metric::TextureResidentPaletteHits);
            }
            return owner;
        };
        const bool rebound = !meta;
        if(!meta){
            if(!resident_images_)return miss(Metric::TextureResidentEmpty);
            const auto& set = resident_images_[ResidentSet(view.identity)];
            const auto& newest = set[0];
            const auto& older = set[1];
            meta = newest && newest->shape.identity != view.identity && older && older->shape.identity == view.identity
                ? older : newest;
        }
        if(!meta)return miss(Metric::TextureResidentEmpty);
        if(meta->shape.identity!=view.identity)return miss(Metric::TextureResidentCollision);
        if(meta->shape.description!=view.description||meta->shape.layout_token!=view.layout_token||meta->source_bytes!=bytes.size())return miss(Metric::TextureResidentShape);
        if(meta->palette&&(!palette||!meta->palette->Matches(palette->View())))return miss(Metric::TextureResidentPaletteChanged);
        if(!meta->proof)return miss(Metric::TextureResidentProofMissing);
        if (meta->allocation && meta->allocation->Released()) return miss(Metric::TextureResidentProofFailed);
        // The renderer may still be consuming the queued CPU snapshot, or may
        // have released its native image. Pin the version before scanning the
        // source stamps so this work only runs for an image we can return.
        auto resource=meta->resource.load(std::memory_order_acquire).lock();
        if (!resource) {
            if (census) temp_recomp::RecordSourceGraphics(Metric::TextureResidentResourceExpired);
            if (rebound && ReusePendingResidentImages() && ReuseQueuedImages()) {
                auto pending = meta->latest.lock();
                if (pending && !pending->GpuOnly() && pending->Matches(view, bytes, palette)) {
                    if (census) temp_recomp::RecordSourceGraphics(Metric::TextureQueuedHits);
                    return pending;
                }
            }
            return {};
        }
        // A retained owner already validates the source, allocation and palette.
        // If that validation fails, do not construct another view of the old image.
        if (auto recent = meta->latest.lock(); recent && recent->GpuOnly()) {
            if (recent->Matches(view, bytes, palette)) return hit(std::move(recent));
            return miss(Metric::TextureResidentProofFailed);
        }
        if (!meta->proof->Unchanged(bytes.data(), bytes.size())) return miss(Metric::TextureResidentProofFailed);
        auto owner=std::make_shared<const InlineTextureRecord>(meta,std::move(resource));meta->latest=owner;return hit(std::move(owner));
    }
    void RememberResidentImage(const std::shared_ptr<const InlineTextureRecord>&owner){
        if(!owner)return;const auto&meta=owner->Residency();if(!meta||!meta->confirmed.load(std::memory_order_acquire))return;
        if(!resident_images_)InitializeResidentImages();
        // Both capacities keep two recent identities per set. Neither entry
        // keeps native textures or their encoded snapshots alive.
        auto& set = resident_images_[ResidentSet(meta->shape.identity)];
        if (set[0] == meta) return;
        // Let another draw find the snapshot while the renderer is processing
        // the earlier draw. This weak entry does not retain the encoded bytes.
        if (ReusePendingResidentImages() && ReuseQueuedImages() && !owner->GpuOnly() && meta->latest.expired())
            meta->latest = owner;
        if (set[0] && set[0]->shape.identity != meta->shape.identity)
            set[1] = std::move(set[0]);
        set[0] = meta;
    }

    static bool ReusePendingResidentImages() {
        static const bool enabled = [] {
            const char* value = std::getenv("TEMP_RECOMP_PENDING_RESIDENT_IMAGE_REUSE");
            return value && std::strcmp(value, "1") == 0;
        }();
        return enabled;
    }

    static bool ReuseQueuedImages(){
        static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_REUSE_QUEUED_IMAGES");
            if(v&&!std::strcmp(v,"0"))return false;if(!v||!std::strcmp(v,"1"))return true;
            throw std::invalid_argument("TEMP_RECOMP_REUSE_QUEUED_IMAGES must be 0 or 1");}();
        return enabled;
    }
    static size_t QueuedSlots(){
        static const size_t slots=[] {const char*v=std::getenv("TEMP_RECOMP_QUEUED_IMAGE_SLOTS");
            // All256 weak slots already exist. Use them without retaining CPU
            // pixels; keep16 as the measured diagnostic reference policy.
            if(!v||!std::strcmp(v,"256"))return size_t(256);
            if(!std::strcmp(v,"16"))return size_t(16);
            throw std::invalid_argument("TEMP_RECOMP_QUEUED_IMAGE_SLOTS must be 16 or 256");}();
        return slots;
    }
    static size_t QueuedSlot(uint32_t identity){return (uint64_t(identity)*11400714819323198485ull)>>(QueuedSlots()==256?56:60);}
    std::shared_ptr<const InlineTextureRecord> QueuedImageFor(const gpu::ImageView&v,std::span<const uint8_t>bytes,bool census,const std::shared_ptr<const InlinePaletteRecord>&palette={})const{
        using Metric=temp_recomp::SourceGraphicsMetric;
        const auto&entry=queued_images_[QueuedSlot(v.identity)];
        if(entry.identity!=v.identity){
            if(census){
                // Identity zero is valid. An expired control block is occupied;
                // only a default weak_ptr is an unused lookup entry.
                const std::weak_ptr<const InlineTextureRecord>empty;
                const bool occupied=entry.owner.owner_before(empty)||empty.owner_before(entry.owner);
                temp_recomp::RecordSourceGraphics(occupied?Metric::TextureQueuedCollision:Metric::TextureQueuedEmpty);
            }
            return {};
        }
        auto owner=entry.owner.lock();
        if(!owner){if(census)temp_recomp::RecordSourceGraphics(Metric::TextureQueuedExpired);return {};}
        if(!owner->Matches(v,bytes,palette)){if(census)temp_recomp::RecordSourceGraphics(Metric::TextureQueuedChanged);return {};}
        if(census)temp_recomp::RecordSourceGraphics(Metric::TextureQueuedHits);
        return owner;
    }
    void RememberQueuedImage(const std::shared_ptr<const InlineTextureRecord>&owner){
        if(!owner)return;auto&entry=queued_images_[QueuedSlot(owner->View().identity)];
        // Both references name complete InlineTextureRecord owners. Comparing
        // control blocks avoids promoting the weak entry on every warm draw.
        if(entry.identity==owner->View().identity &&
           !entry.owner.owner_before(owner) && !owner.owner_before(entry.owner))return;
        entry.identity=owner->View().identity;entry.owner=owner;
    }
    enum:uint16_t{U=1,V=2,W=4,Min=8,Mag=16,Mip=32,Bias=64,LodMin=128,LodMax=256,Border=512,Anisotropy=1024};
public:
    static constexpr size_t ByteLimit=8u<<20;
    static bool Method(uint32_t m) { return IsInlineTextureMethod(m); }
    void Reset(){images_=palettes_=controls_=alpha_kill_written_=alpha_kill_enabled_=0;sampler_.fill(0);bump_.Reset();cache_.fill({});palette_cache_.fill({});palette_colours_.reset();queued_images_.fill({});resident_images_.reset();}
    bool HasOverrides()const{return images_||palettes_||controls_||std::any_of(sampler_.begin(),sampler_.end(),[](auto value){return value!=0;});}
    void ApiTexture(unsigned stage){
        if(stage>=4)throw std::invalid_argument("Invalid inline texture stage");
        images_&=~(1u<<stage);controls_&=~(1u<<stage);cache_[stage].reset();
    }
    void ApiPalette(unsigned stage){if(stage>=4)throw std::invalid_argument("Invalid inline palette stage");palettes_&=~(1u<<stage);palette_cache_[stage].reset();}
    void ApiSampler(unsigned stage,uint32_t state){
        if(stage>=4)return;uint16_t mask=0;
        switch(state){
        case gpu::kTssAddressU:mask=U;break;case gpu::kTssAddressV:mask=V;break;case gpu::kTssAddressW:mask=W;break;
        case gpu::kTssMinFilter:mask=Min|Anisotropy;break;case gpu::kTssMagFilter:mask=Mag|Anisotropy;break;
        case gpu::kTssMaxAnisotropy:mask=Anisotropy;break;
        case gpu::kTssMipFilter:mask=Mip|LodMax;break;
        case gpu::kTssMipLodBias:mask=Bias;break;case gpu::kTssMaxMipLevel:mask=LodMin;break;case gpu::kTssBorderColor:mask=Border;break;
        }sampler_[stage]&=~mask;
    }
    void ApiBump(unsigned stage, uint32_t state) noexcept {
        if (stage < 4 && state >= gpu::kTssBumpEnvMat00 && state <= gpu::kTssBumpEnvLOffset)
            bump_.ApiWrite(stage, state - gpu::kTssBumpEnvMat00);
    }
    const InlineBumpEnvironment& BumpEnvironment() const noexcept { return bump_; }
    void ApiAlphaKill(unsigned stage) noexcept { alpha_kill_written_ &= ~(1u << stage); }
    std::optional<uint8_t> ApplyAlphaKill(const gpu::State& state) const noexcept {
        if (!alpha_kill_written_) return {};
        auto mask = uint8_t(alpha_kill_enabled_ & alpha_kill_written_);
        for (unsigned stage = 0; stage < 4; ++stage) {
            const auto bit = uint8_t(1u << stage);
            if (!(alpha_kill_written_ & bit) && state.tss[stage][gpu::kTssAlphaKill] == kControlAlphaKill)
                mask |= bit;
        }
        return mask;
    }

    void Write(std::span<uint32_t>bank,uint32_t method,uint32_t value){
        if(!Method(method)||bank.size()<simple::kWordCount)throw std::invalid_argument("Invalid inline texture word");
        const auto stage=(method-0x1b00)/64,field=(method-0x1b00)&63;
        bank[method/4]=value;
        if (field >= 40) {
            bump_.Write(stage, (field - 40) / 4, value);
            return;
        }
        if(field==0||field==4||field==16||field==28)images_|=1u<<stage;
        if(field==32)palettes_|=1u<<stage;
        if(field==8)sampler_[stage]|=U|V|W;
        if(field==20)sampler_[stage]|=Min|Mag|Mip|Bias;
        if(field==12){
            // CONTROL0 changes activation and sampling limits for the current
            // binding, which may still be the image supplied by the API.
            controls_|=1u<<stage;
            sampler_[stage]|=LodMin|LodMax|Anisotropy;
            const auto stage_bit = uint8_t(1u << stage);
            alpha_kill_written_ |= stage_bit;
            alpha_kill_enabled_ &= ~stage_bit;
            if (value & kControlAlphaKill) alpha_kill_enabled_ |= stage_bit;
        }
        if(field==36)sampler_[stage]|=Border;
    }
    template<bool SharedOwners=true,class Map,class Contains,class Pointer>
    auto Capture(gpu::State& state,std::span<const uint32_t> bank,uint32_t physical_size,
                 Map&& map,Contains&& contains,Pointer&& pointer,uint8_t sampled=15){
        return CaptureInternal<SharedOwners>(state,bank,physical_size,std::forward<Map>(map),
            std::forward<Contains>(contains),std::forward<Pointer>(pointer),sampled);
    }
    // The indexed path hands off the unique references. Its caller keeps the
    // moved owners alive until immutable geometry accepts them.
    template<class Map,class Contains,class Pointer,class TakeOwner>
    std::optional<size_t> CaptureGeometryOwners(gpu::State& state,std::span<const uint32_t> bank,
        uint32_t physical_size,Map&& map,Contains&& contains,Pointer&& pointer,uint8_t sampled,TakeOwner&& take_owner){
        const auto captured=CaptureInternal<false>(state,bank,physical_size,std::forward<Map>(map),
            std::forward<Contains>(contains),std::forward<Pointer>(pointer),sampled,std::forward<TakeOwner>(take_owner));
        if(!captured)return {};
        return captured->bytes;
    }

private:
    // Caller holds a backing lease for Describe,validation,and all byte reads.
    // Returns ownership to attach to the recorded draw before releasing the lease.
    // Indexed publication transfers the individual immutable owners into its
    // geometry record immediately. A value holder avoids a temporary control
    // block there; shared callers retain the original container lifetime.
    template<bool SharedOwners=true,class Map,class Contains,class Pointer,class VisitOwner=std::nullptr_t>
    std::conditional_t<SharedOwners,std::shared_ptr<const InlineTextureOwners>,std::optional<InlineTextureOwners>> CaptureInternal(gpu::State&state,std::span<const uint32_t>bank,
        uint32_t physical_size,Map&&map,Contains&&contains,Pointer&&pointer,uint8_t sampled=15,VisitOwner&& visit_owner={}){
        if(sampled&~15u)throw std::invalid_argument("Invalid sampled image stage mask");
        if(sampled==15&&!HasOverrides())return {};
        if(bank.size()<simple::kWordCount)throw std::invalid_argument("Short inline texture bank");
        TEMP_XBE_ZONE("Native inline texture capture");
        const bool reuse_queued=ReuseQueuedImages();
        const bool census=TraceInlineTextureReuse();using Metric=temp_recomp::SourceGraphicsMetric;
        if(census)temp_recomp::RecordSourceGraphics(Metric::TextureCaptureCalls);
        std::conditional_t<SharedOwners,std::shared_ptr<InlineTextureOwners>,std::optional<InlineTextureOwners>> owners;
        if constexpr(SharedOwners)owners=std::make_shared<InlineTextureOwners>();
        else owners.emplace();
        auto images=state.images;auto textures=state.textures;auto samplers=state.samplers;
        std::array<StagedOwner<InlineTextureRecord>,4>next_cache{
            StagedOwner<InlineTextureRecord>(cache_[0]),StagedOwner<InlineTextureRecord>(cache_[1]),
            StagedOwner<InlineTextureRecord>(cache_[2]),StagedOwner<InlineTextureRecord>(cache_[3])};
        std::array<StagedOwner<InlinePaletteRecord>,4>next_palettes{
            StagedOwner<InlinePaletteRecord>(palette_cache_[0]),StagedOwner<InlinePaletteRecord>(palette_cache_[1]),
            StagedOwner<InlinePaletteRecord>(palette_cache_[2]),StagedOwner<InlinePaletteRecord>(palette_cache_[3])};
        auto next_revision=revision_;auto palette_views=state.palette_views;auto palettes=state.palettes;
        auto capture_palette=[&](unsigned stage,std::span<const uint32_t>w,bool active){
                palettes[stage]=0;palette_views[stage]={};
                if(active){
                    const auto word=w[8],offset=word&0xffffffc0u,count=256u>>((word>>2)&3),size=count*4,identity=map(offset);
                    if((word&0x33)||offset>=physical_size||size>physical_size-offset||!contains(identity,size)||owners->bytes>ByteLimit-size)
                        throw std::invalid_argument("Inline palette DMA/backing/byte limit");
                    const std::span<const uint32_t>colours{static_cast<const uint32_t*>(pointer(identity)),count};
                    if(!next_palettes[stage]||!next_palettes[stage]->Matches(identity,colours)){
                        std::shared_ptr<const InlinePaletteRecord>shared;
                        for(unsigned other=0;other<4;++other)if(other!=stage&&next_palettes[other]&&next_palettes[other]->Matches(identity,colours)){shared=next_palettes[other];break;}
                        if (!shared) shared = CapturePalettePayload(identity, colours);
                        next_palettes[stage] = std::move(shared);
                    }
                    owners->palettes[stage]=next_palettes[stage];owners->bytes+=size;palette_views[stage]=next_palettes[stage]->View();
                }else next_palettes[stage].reset();
        };
        for(unsigned stage=0;stage<4;++stage){
            const auto w=bank.subspan((0x1b00+stage*64)/4,16);
            const bool inline_image=images_&(1u<<stage);
            const bool inline_control=controls_&(1u<<stage);
            const bool bound=inline_image||gpu::ImageBound(images[stage])||textures[stage];
            const bool enabled=bound&&(!(inline_image||inline_control)||(w[3]&(1u<<30)));
            const bool needed=bool(sampled>>stage&1);
            bool palette_prepared=false;std::shared_ptr<const InlinePaletteRecord>image_palette;
            if(!needed){images[stage]={};textures[stage]=0;palette_views[stage]={};palettes[stage]=0;}
            if(inline_image||(inline_control&&!enabled)){
                images[stage]={};textures[stage]=0;
                if(inline_image&&enabled&&needed){
                    // Both Xbox DMA selectors address the adapter's bounded
                    // physical backing. Zero and the reserved selector reject.
                    const auto dma=w[1]&3;
                    const uint32_t dimensions=(w[1]>>4)&15,depth=1u<<(w[1]>>28);
                    if((dma!=1&&dma!=2)||!(w[1]&8)||(dimensions!=2&&dimensions!=3)||(depth>1&&(dimensions!=3||(w[1]&4))))
                        throw std::invalid_argument("Unsupported inline texture DMA/cube/border/dimension");
                    if(w[3]&~(0x7ffffff0u|kControlAlphaKill))throw std::invalid_argument("Unsupported inline texture control flags "+std::to_string(w[3]&15));
                    gpu::TextureDesc d;d.data=map(w[0]);d.format=(w[1]>>8)&255;d.cube=w[1]&4;
                    const auto&f=gpu::Format(d.format);
                    d.depth=depth;
                    if(!f.bits||f.host==gpu::Host::None)
                        throw std::invalid_argument("Unsupported inline texture format "+std::to_string(d.format));
                    d.linear=!f.swizzled&&!f.compressed;d.levels=(w[1]>>16)&15;
                    if(!d.levels)throw std::invalid_argument("Inline texture has no levels");
                    if(d.linear){d.width=w[7]>>16;d.height=w[7]&65535;d.pitch=w[4]>>16;
                        // One texel with a 64-byte pitch has a size word of 0, so the library sends neither
                        // pitch nor image size and the sampler keeps the last ones. Before any were sent, read
                        // the texel that word stands for (the CDX demo launcher's 1x1 colour textures).
                        if(!w[4]&&!w[7]){d.width=d.height=1;d.pitch=64;}
                        if(d.levels!=1||!d.pitch||uint64_t(d.width)*f.bits>uint64_t(d.pitch)*8)
                            throw std::invalid_argument("Invalid inline linear texture pitch/levels");}
                    else{d.width=1u<<((w[1]>>20)&15);d.height=1u<<((w[1]>>24)&15);d.pitch=d.width*f.bits/8;}
                    // The console's largest volume has 512 texels on a side
                    if((d.cube&&(d.linear||d.width!=d.height))||!d.width||!d.height||d.width>4096||d.height>4096||
                       (depth>1&&(d.linear||d.width>512||d.height>512||depth>512))||
                       d.levels>std::bit_width(std::max({d.width,d.height,depth})))
                        throw std::invalid_argument("Invalid inline texture extent/levels");
                    // Kept from an earlier, larger texture, a linear pitch and size can reach past the end of
                    // memory. Those rows do not exist; the sampler reads only the ones that do (the CDX demo
                    // launcher's 1x1 texture at the top of memory after a full-screen one).
                    if(d.linear&&depth==1&&w[0]<physical_size)
                        if(const uint64_t rows=(physical_size-w[0])/d.pitch;rows&&rows<d.height)d.height=uint32_t(rows);
                    const uint64_t bytes=temp_recomp::XboxEncodedTextureBytes(d,f);
                    if(!bytes||bytes>ByteLimit)throw std::invalid_argument("Inline texture byte limit");
                    if(w[0]>=physical_size||bytes>physical_size-w[0]||!contains(d.data,uint32_t(bytes)))
                        throw std::invalid_argument("Inline texture backing limit");
                    gpu::ImageView view;view.identity=d.data;view.layout_token=uint64_t(d.pitch)<<32|d.format;
                    const auto host=gpu::HostStorage(d,f);
                    // A depth format samples the depth buffer at that address, described as header textures are
                    view.description={d.width,d.height,depth,d.levels,host==gpu::Host::BC1?gpu::ImageFormat::BC1:
                        host==gpu::Host::BC2?gpu::ImageFormat::BC2:host==gpu::Host::BC3?gpu::ImageFormat::BC3:
                        host==gpu::Host::R32F?gpu::ImageFormat::R32Float:gpu::ImageFormat::Bgra8,
                        uint8_t((d.linear?gpu::ImageRectCoordinates:0)|(d.format==0x0b?gpu::ImagePalette:0)|(d.cube?gpu::ImageCube:0)|
                                (gpu::OpaqueColorFormat(d.format)?gpu::ImageOpaqueAlpha:0)),
                        uint8_t(f.depth?(temp_recomp::IsF24Depth(d.format)?gpu::kF24ShadowDepth:(d.format==0x2c||d.format==0x30)?2:1):0),
                        uint8_t(w[5]>>28)};
                    if(f.depth&&(depth>1||d.cube||view.description.signed_channels))
                        throw std::invalid_argument("Unsupported inline depth texture shape "+std::to_string(d.format));
                    if(view.description.flags&gpu::ImageOpaqueAlpha)view.description.signed_channels&=~gpu::ImageSignedAlpha;
                    if(view.description.signed_channels&&(view.description.flags&gpu::ImagePalette))
                        throw std::invalid_argument("Signed channels of an indexed inline texture are unsupported");
                    if((view.description.flags&gpu::ImagePalette)&&(palettes_&(1u<<stage))&&
                       (gpu::ImmutablePaletteHashEnabled()||(NativeImageReuseEnabled()&&NativePaletteImageReuseEnabled()))){
                        capture_palette(stage,w,true);palette_prepared=true;image_palette=next_palettes[stage];
                        if(owners->bytes>ByteLimit-bytes)throw std::invalid_argument("Inline image/palette combined byte limit");
                    }
                    const std::span<const uint8_t>bytes_view{static_cast<const uint8_t*>(pointer(d.data)),size_t(bytes)};
                    const bool stage_hit=next_cache[stage]&&next_cache[stage]->Matches(view,bytes_view,image_palette);
                    if(census)temp_recomp::RecordSourceGraphics(stage_hit?Metric::TextureStageHits:Metric::TextureStageMisses);
                    if(!stage_hit){
                        std::shared_ptr<const InlineTextureRecord> shared;
                        for(unsigned other=0;other<4;++other)if(other!=stage&&next_cache[other]&&next_cache[other]->Matches(view,bytes_view,image_palette)){shared=next_cache[other];break;}
                        if(shared&&census)temp_recomp::RecordSourceGraphics(Metric::TextureOtherStageHits);
                        if(!shared&&NativeImageReuseEnabled()){
                            shared=ResidentImageFor(view,bytes_view,census,image_palette);
                        }
                        if(!shared&&reuse_queued)shared=QueuedImageFor(view,bytes_view,census,image_palette);
                        if(shared)next_cache[stage]=std::move(shared);
                        else{
                            if(owners->bytes>ByteLimit-bytes)throw std::invalid_argument("Inline texture combined byte limit");
                            if(next_revision==UINT64_MAX)throw std::overflow_error("Inline image revision exhausted");
                            TEMP_XBE_ZONE("Native inline texture snapshot");
                            next_cache[stage]=InlineTextureRecord::Capture(view,bytes_view,++next_revision,image_palette);
                            if(census){const auto copied=next_cache[stage]->CopiedBytes();
                                temp_recomp::RecordSourceGraphics(Metric::TextureSnapshots);temp_recomp::RecordSourceGraphics(Metric::TextureSnapshotBytes,copied);
                                if(view.description.flags&gpu::ImagePalette){temp_recomp::RecordSourceGraphics(Metric::TextureSnapshotPaletteRecords);temp_recomp::RecordSourceGraphics(Metric::TextureSnapshotPaletteBytes,copied);}}
                        }
                    }
                    // A continuously bound CPU snapshot can outlive its first
                    // upload. Promote it only through the same current-source
                    // proof and immutable GPU-owner checks as an ordinary rebind.
                    // Matches alone is insufficient: equal bytes can have a
                    // stale proof after an intervening write. Staging preserves
                    // rollback if a later stage refuses this capture.
                    if(stage_hit&&NativeImageReuseEnabled()&&PromoteBoundImageEnabled()&&!next_cache[stage]->GpuOnly()){
                        const auto&meta=next_cache[stage]->Residency();
                        if(meta&&meta->confirmed.load(std::memory_order_acquire)){
                            if(auto resident=ResidentImageFor(view,bytes_view,census,image_palette,meta)){
                                next_cache[stage]=std::move(resident);
                            }
                        }
                    }
                    if(image_palette)if(auto paired=next_cache[stage]->Palette()){
                        next_palettes[stage]=std::move(paired);owners->palettes[stage]=next_palettes[stage];palette_views[stage]=next_palettes[stage]->View();
                    }
                    // One image on several stages (a filter's taps) is held, and counted, once.
                    bool counted=false;
                    for(unsigned prior=0;prior<stage;++prior)counted|=owners->images[prior].get()==next_cache[stage].operator->();
                    if(!counted){
                        if(owners->bytes>ByteLimit-bytes)throw std::invalid_argument("Inline texture combined byte limit");
                        owners->bytes+=bytes;
                    }
                    owners->images[stage]=next_cache[stage];images[stage]=next_cache[stage]->View();
                }else next_cache[stage].reset();
            }
            if((palettes_&(1u<<stage))&&!palette_prepared)capture_palette(stage,w,enabled&&needed&&(images[stage].description.flags&gpu::ImagePalette));
            if(enabled&&(images[stage].description.flags&gpu::ImagePalette)&&!palette_views[stage].colours&&!palettes[stage])
                throw std::invalid_argument("Indexed inline texture has no verified palette");
            if(sampler_[stage]&&enabled){
                auto& s=samplers[stage];const auto mask=sampler_[stage];
                if(w[5]>>28&&needed&&!inline_image)throw std::invalid_argument("Signed channels of a texture the API bound are unsupported");
                const auto min=(w[5]>>16)&255,mag=(w[5]>>24)&15;
                // Min 7 and mag 4 are the LOD 0 convolution filters; bits 13-15 name their kernel. They are taken
                // together only: one alone would need the level of detail to choose between two filters.
                const auto kernel=(w[5]>>13)&7;
                const bool convolution=min==7&&mag==4&&(kernel==1||kernel==2);
                if((mask&(Min|Mip))&&!convolution&&(min<1||min>6))throw std::invalid_argument("Unsupported inline texture min filter");
                if((mask&Mag)&&!convolution&&(mag<1||mag>2))throw std::invalid_argument("Unsupported inline texture mag filter");
                auto flag=[&](unsigned bit,bool set){s.flags=set?s.flags|bit:s.flags&~bit;};
                if(mask&Min)flag(gpu::kSamplerMinLinear,convolution||min==2||min==4||min==6);
                if(mask&Mag)flag(gpu::kSamplerMagLinear,convolution||mag==2);
                if(mask&Mip){flag(gpu::kSamplerMipEnabled,!convolution&&min>=3);flag(gpu::kSamplerMipLinear,!convolution&&min>=5);}
                if(mask&(Min|Mag)){flag(gpu::kSamplerQuincunx,convolution&&kernel==1);flag(gpu::kSamplerGaussian,convolution&&kernel==2);}
                const auto address = [&](uint32_t mode) {
                    switch (mode) {
                    case 1: return gpu::SamplerAddress::Wrap;
                    case 2: return gpu::SamplerAddress::Mirror;
                    case 3: return gpu::SamplerAddress::Clamp;
                    case 4: return gpu::SamplerAddress::Border;
                    case 5: return gpu::SamplerAddress::ClampWithBorder;
                    default: throw std::invalid_argument("Unsupported inline texture address mode");
                    }
                };
                if (mask & U) s.address_u = address(w[2] & 15);
                if (mask & V) s.address_v = address((w[2] >> 8) & 15);
                if (mask & W) s.address_w = address((w[2] >> 16) & 15);
                if(mask&Bias){const auto bits=w[5]&8191;s.mip_bias=float(int(bits^4096)-4096)/256.f;}
                if(mask&LodMin)s.min_lod=float((w[3]>>18)&4095)/256.f;
                if(mask&LodMax)s.max_lod=float((w[3]>>6)&4095)/256.f;
                if(mask&Anisotropy)s.max_anisotropy=1u<<((w[3]>>4)&3);
                if(mask&Border)s.border={float((w[9]>>16)&255)/255,float((w[9]>>8)&255)/255,float(w[9]&255)/255,float(w[9]>>24)/255};
                // Raw hardware wrapping is explicit,not inferred from UV bounds.
                s.flags&=~(gpu::kSamplerClampUnitU|gpu::kSamplerClampUnitV);
            }
        }
        if constexpr(std::is_same_v<std::remove_cvref_t<VisitOwner>,std::nullptr_t>){
        owners->bytes=0;
        for(unsigned stage=0;stage<4;++stage){
            bool image_seen=false,palette_seen=false;
            for(unsigned prior=0;prior<stage;++prior){
                image_seen|=owners->images[stage]==owners->images[prior];
                palette_seen|=owners->palettes[stage]==owners->palettes[prior];
            }
            if(owners->images[stage]&&!image_seen)owners->bytes+=owners->images[stage]->RetainedBytes();
            if(owners->palettes[stage]&&!palette_seen)owners->bytes+=owners->palettes[stage]->View().count*sizeof(uint32_t);
        }
        }
        for(unsigned stage=0;stage<4;++stage){
            next_cache[stage].Commit(cache_[stage]);next_palettes[stage].Commit(palette_cache_[stage]);
        }
        revision_=next_revision;
        if(reuse_queued)for(const auto&owner:cache_)RememberQueuedImage(owner);
        if(NativeImageReuseEnabled())for(const auto&owner:cache_)RememberResidentImage(owner);
        state.images=images;state.textures=textures;state.samplers=samplers;state.palette_views=palette_views;state.palettes=palettes;
        // These five fields occupy one contiguous published state range.
        constexpr size_t start=offsetof(gpu::State,samplers);
        constexpr size_t end=offsetof(gpu::State,images)+sizeof(state.images);
        state.Mark(&state.samplers,end-start);
        if constexpr(!std::is_same_v<std::remove_cvref_t<VisitOwner>,std::nullptr_t>){
        // The capture guards above retain the existing per-stage byte cap.
        // Queue retention counts actual immutable allocations, not bindings:
        // multiple stages can reference the exact same image/palette owner.
        owners->bytes=temp_recomp::TransferTextureOwnerFootprint(owners->images,owners->palettes,
            [](const InlineTextureRecord& image) noexcept {return image.RetainedBytes();},
            [](const InlinePaletteRecord& palette) noexcept {return size_t(palette.View().count)*sizeof(uint32_t);},
            visit_owner);
        }
        return owners;
    }
};
} // namespace xdk
