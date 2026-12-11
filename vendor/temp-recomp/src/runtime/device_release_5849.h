#pragma once

#include "guest_cpu_gate.h"
#include <array>
#include <cstdint>
#include <mutex>
#include <stdexcept>

namespace temp_recomp {

// Layout is selected by the ordinary library scanner. Only the reviewed
// release ABI is admitted. Runtime pointers come from the generated symbols.
struct DeviceReleaseLayout5849 {
    uint32_t reference, bytes, time;
    uint32_t target, depth, index, textures, palettes;
    uint32_t stream_bytes, stream_resource;

    constexpr bool Valid() const {
        return reference == 0x938 && bytes == 0x24a0 && time == 0x2c &&
            target == 0x1a04 && depth == 0x1a08 && index == 0x7a0 &&
            textures == 0xf88 && palettes == 0xf98 && stream_bytes == 12 && stream_resource == 8;
    }
};

// Run after all older device work is finished and after preparing any live
// target contents. The callback for an ordinary final reference still runs
// the real typed Xbox destructor.
template<class ReadWord, class WriteWord, class InternalRelease, class Destroy>
void DropDeviceBindings5849(const DeviceReleaseLayout5849& layout, uint32_t device, uint32_t streams,
                            ReadWord read, WriteWord write, InternalRelease release, Destroy destroy) {
    if (!layout.Valid() || !device || !streams) throw std::logic_error("Unsupported 5849 device release layout");

    const uint32_t stamp = read(device + layout.time);
    for (const uint32_t slot : {layout.target, layout.depth}) {
        const uint32_t surface = read(device + slot);
        if (!surface) continue;
        const uint32_t parent = read(surface + 20);
        write((parent ? parent : surface) + 8, stamp);
        release(surface);
        write(device + slot, 0);
    }

    constexpr uint32_t ref_mask = 0x78ffff;
    constexpr uint32_t internal_ref = 0x80000;
    const auto drop = [&](uint32_t at) {
        const uint32_t resource = read(at);
        if (!resource) return;
        const uint32_t common = read(resource);
        if (!(common & 0x780000)) throw std::logic_error("Device binding has no internal reference");
        const uint32_t next = common - internal_ref;
        write(resource, next);
        if (!(next & ref_mask)) destroy(resource);
    };

    drop(device + layout.index);
    for (uint32_t stage = 0; stage < 4; ++stage) {
        drop(device + layout.textures + stage * 4);
        drop(device + layout.palettes + stage * 4);
    }
    for (uint32_t stream = 0; stream < 16; ++stream)
        drop(streams + stream * layout.stream_bytes + layout.stream_resource);
    for (uint32_t offset = 0; offset < layout.stream_bytes * 16; offset += 4) write(streams + offset, 0);
}

// This owner is accessed under the graphics producer lock. Its wait sites
// deliberately leave that lock available to the callbacks they wait for.
class DeviceRelease5849 {
    enum class Phase { Empty, Published, Retiring, Unusable };
    Phase phase_ = Phase::Empty;

public:
    bool Published() const noexcept { return phase_ == Phase::Published; }
    bool Empty() const noexcept { return phase_ == Phase::Empty; }
    bool Retiring() const noexcept { return phase_ == Phase::Retiring; }

    template<class WriteWord>
    void Publish(const DeviceReleaseLayout5849& layout, uint32_t device, WriteWord write) {
        if (!Empty() || !layout.Valid() || !device) throw std::logic_error("Invalid 5849 device publication");
        write(device + layout.reference, 1);
        phase_ = Phase::Published;
    }

    template<class ReadWord, class WriteWord>
    uint32_t BeginRelease(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock, const DeviceReleaseLayout5849& layout,
                          uint32_t device, uint32_t publication, ReadWord read, WriteWord write) {
        if (!lock.owns_lock() || !Published() || !layout.Valid() || read(publication) != device)
            throw std::logic_error("5849 release requires a published device generation");

        const uint32_t refs = read(device + layout.reference);
        if (!refs) throw std::logic_error("Published 5849 device has no reference");
        write(device + layout.reference, refs - 1);
        if (refs == 1) phase_ = Phase::Retiring;
        return refs - 1;
    }

    template<class WriteWord>
    void RestoreLastReference(const DeviceReleaseLayout5849& layout, uint32_t device, WriteWord write) {
        if (!Retiring()) throw std::logic_error("5849 rollback requires a retiring device");
        write(device + layout.reference, 1);
        phase_ = Phase::Published;
    }

    template<class ReadWord, class WriteWord, class StopRefresh, class SealCallbacks, class Dispose>
    void FinishRetirement(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock, const DeviceReleaseLayout5849& layout,
                          uint32_t device, uint32_t publication, ReadWord read, WriteWord write,
                          StopRefresh stop_refresh, SealCallbacks seal_callbacks, Dispose dispose) {
        if (!lock.owns_lock() || !Retiring())
            throw std::logic_error("5849 cleanup requires ownership of the retiring device");
        auto await = [&](auto&& wait) {
            lock.unlock();
            try { wait(); }
            catch (...) {
                lock.lock();
                throw;
            }
            lock.lock();
        };
        try {
            auto refresh = stop_refresh();
            await([&] { if (refresh.valid()) refresh.get(); });

            // In-flight refresh callbacks can enqueue GPU completions before
            // they return. Close GPU admission only after refresh retirement.
            // A callback can leave inline source commands after it returns.
            // Consume those words and retire any resulting callbacks before the
            // adapter reports that there is no remaining dispatcher to join.
            while (auto gpu = seal_callbacks()) await(gpu);

            if (read(publication) != device || read(device + layout.reference) != 0)
                throw std::logic_error("5849 retiring device publication changed");
            dispose();
            write(publication, 0);
            for (uint32_t offset = 0; offset < layout.bytes; offset += 4) write(device + offset, 0);
            phase_ = Phase::Empty;
        } catch (...) {
            phase_ = Phase::Unusable;
            throw;
        }
    }
};

} // namespace temp_recomp
