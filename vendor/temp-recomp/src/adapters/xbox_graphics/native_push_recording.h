// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Push buffers a title records with the device the runtime replaces (D3DDevice_BeginPushBuffer, EndPushBuffer,
// RunPushBuffer). That device writes no hardware commands, so a recording keeps what the console's buffer holds in
// another form: every write the recorded calls made to the device state, in order, with the draws between them.
// A run applies those writes over the state at the time of the run, the way the console's buffer only sets what the
// recording set, and leaves them there as the hardware does. Draw data the console copies into its buffer (indices,
// vertices of user pointer and immediate draws) is copied here too; vertex buffers and textures are read at the run.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "../../render/native_graphics_state.h"

namespace xdk {

// Every State member is copied as bytes except the three shared programs, which are copied as owners.
#define TEMP_PUSH_RECORDING_TRIVIAL(member) \
    static_assert(std::is_trivially_copyable_v<decltype(gpu::State::member)>, "State::" #member " needs a typed copy");
TEMP_PUSH_RECORDING_TRIVIAL(pixel_texture) TEMP_PUSH_RECORDING_TRIVIAL(controls) TEMP_PUSH_RECORDING_TRIVIAL(rs)
TEMP_PUSH_RECORDING_TRIVIAL(tss) TEMP_PUSH_RECORDING_TRIVIAL(pipeline) TEMP_PUSH_RECORDING_TRIVIAL(pipeline_dynamic)
TEMP_PUSH_RECORDING_TRIVIAL(samplers) TEMP_PUSH_RECORDING_TRIVIAL(textures) TEMP_PUSH_RECORDING_TRIVIAL(palettes)
TEMP_PUSH_RECORDING_TRIVIAL(palette_views) TEMP_PUSH_RECORDING_TRIVIAL(images) TEMP_PUSH_RECORDING_TRIVIAL(streams)
TEMP_PUSH_RECORDING_TRIVIAL(vsc) TEMP_PUSH_RECORDING_TRIVIAL(psc) TEMP_PUSH_RECORDING_TRIVIAL(viewport)
TEMP_PUSH_RECORDING_TRIVIAL(rt) TEMP_PUSH_RECORDING_TRIVIAL(zs) TEMP_PUSH_RECORDING_TRIVIAL(scissors)
TEMP_PUSH_RECORDING_TRIVIAL(surface_clip) TEMP_PUSH_RECORDING_TRIVIAL(transforms) TEMP_PUSH_RECORDING_TRIVIAL(material)
TEMP_PUSH_RECORDING_TRIVIAL(lights) TEMP_PUSH_RECORDING_TRIVIAL(fragment) TEMP_PUSH_RECORDING_TRIVIAL(fixed_vertex)
TEMP_PUSH_RECORDING_TRIVIAL(pixel_controls)
#undef TEMP_PUSH_RECORDING_TRIVIAL

class NativePushRecording {
public:
    enum class Kind : uint8_t { Bytes, VertexShader, PixelShader, FixedPixel, Draw, UserVertices };
    struct Op {
        Kind kind;
        uint32_t offset = 0, bytes = 0, data = 0;  // Bytes: State range and its copy in data_; draws: their copy
        uint32_t primitive = 0, start = 0, count = 0, stride = 0;
        bool indexed = false;
        std::shared_ptr<gpu::VertexShader> vs;
        std::shared_ptr<gpu::PixelShader> ps;
        std::shared_ptr<const gpu::FixedPixelProgram> fixed_pixel;
    };

    NativePushRecording(const gpu::State& recorded, uint32_t buffer, uint32_t data)
        : state_(&recorded), buffer_(buffer), data_address_(data) {
        const auto at = [&](const void* member) {
            return size_t(static_cast<const uint8_t*>(member) - reinterpret_cast<const uint8_t*>(&recorded));
        };
        typed_[0] = {at(&recorded.vs), sizeof(recorded.vs), Kind::VertexShader};
        typed_[1] = {at(&recorded.ps), sizeof(recorded.ps), Kind::PixelShader};
        typed_[2] = {at(&recorded.fixed_pixel), sizeof(recorded.fixed_pixel), Kind::FixedPixel};
        end_ = at(&recorded.dirty);
    }

    uint32_t Buffer() const noexcept { return buffer_; }
    uint32_t Data() const noexcept { return data_address_; }
    size_t Draws() const noexcept { return draws_; }
    size_t Writes() const noexcept { return ops_.size() - draws_; }
    std::span<const Op> Ops() const noexcept { return ops_; }
    const uint8_t* Copy(uint32_t at) const noexcept { return data_.data() + at; }

    // A setter that takes no device lock may write from another guest thread.
    void Written(size_t offset, size_t bytes) {
        if (offset > end_ || bytes > end_ - offset) throw std::out_of_range("Recorded state write leaves the state");
        std::lock_guard<std::mutex> lock(mutex_);
        const auto* state = state_;
        const auto* base = reinterpret_cast<const uint8_t*>(state);
        size_t at = offset;
        const size_t stop = offset + bytes;
        while (at < stop) {
            const Typed* next = nullptr;
            for (const auto& t : typed_)
                if (t.offset + t.bytes > at && t.offset < stop && (!next || t.offset < next->offset)) next = &t;
            const size_t plain_end = next ? std::max(at, next->offset) : stop;
            if (plain_end > at) AddBytes(base, at, plain_end - at);
            if (!next) break;
            Op op{next->kind};
            if (next->kind == Kind::VertexShader) op.vs = state->vs;
            else if (next->kind == Kind::PixelShader) op.ps = state->ps;
            else op.fixed_pixel = state->fixed_pixel;
            ops_.push_back(std::move(op));
            at = next->offset + next->bytes;
        }
    }

    void Draw(uint32_t primitive, uint32_t start, uint32_t count, const uint8_t* indices) {
        std::lock_guard<std::mutex> lock(mutex_);
        Op op{Kind::Draw};
        op.primitive = primitive, op.start = start, op.count = count, op.indexed = indices != nullptr;
        if (indices) op.data = Store(indices, size_t(count) * 2), op.bytes = count * 2;
        ops_.push_back(std::move(op));
        ++draws_;
    }

    void UserVertices(uint32_t primitive, uint32_t count, const void* vertices, uint32_t stride) {
        const uint64_t bytes = uint64_t(count) * stride;
        if (!vertices || !stride || bytes > (64u << 20)) throw std::invalid_argument("Recorded user vertices");
        std::lock_guard<std::mutex> lock(mutex_);
        Op op{Kind::UserVertices};
        op.primitive = primitive, op.count = count, op.stride = stride, op.bytes = uint32_t(bytes);
        op.data = Store(vertices, size_t(bytes));
        ops_.push_back(std::move(op));
        ++draws_;
    }

    void Finish() {
        std::lock_guard<std::mutex> lock(mutex_);
        ops_.shrink_to_fit();
        data_.shrink_to_fit();
    }

private:
    struct Typed {
        size_t offset = 0, bytes = 0;
        Kind kind = Kind::Bytes;
    };

    uint32_t Store(const void* source, size_t bytes) {
        if (data_.size() + bytes > (256u << 20)) throw std::length_error("Recorded push buffer data");
        const uint32_t at = uint32_t(data_.size());
        data_.resize(data_.size() + bytes);
        if (bytes) std::memcpy(data_.data() + at, source, bytes);
        return at;
    }
    // The newest write of the same range replaces the one before it when no draw came between them.
    void AddBytes(const uint8_t* base, size_t offset, size_t bytes) {
        if (!ops_.empty()) {
            auto& last = ops_.back();
            if (last.kind == Kind::Bytes && last.offset == offset && last.bytes == bytes) {
                std::memcpy(data_.data() + last.data, base + offset, bytes);
                return;
            }
        }
        Op op{Kind::Bytes};
        op.offset = uint32_t(offset), op.bytes = uint32_t(bytes);
        op.data = Store(base + offset, bytes);
        ops_.push_back(std::move(op));
    }

    std::mutex mutex_;
    const gpu::State* state_ = nullptr;
    uint32_t buffer_ = 0, data_address_ = 0;
    size_t end_ = 0, draws_ = 0;
    Typed typed_[3];
    std::vector<Op> ops_;
    std::vector<uint8_t> data_;
};

}  // namespace xdk
