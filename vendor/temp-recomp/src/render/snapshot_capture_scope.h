#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace temp_recomp {

// Bound to one immutable CPU payload. This interface provides no detached
// authority for GPU images, allocation lifetimes, or other byte ranges.
class SnapshotInteriorProof {
public:
    virtual ~SnapshotInteriorProof() = default;
    virtual size_t BudgetBytes() const noexcept = 0;
};

class SnapshotCaptureScope final {
public:
    using Proof = std::unique_ptr<const SnapshotInteriorProof>;
    using Copy = const uint8_t* (*)(void*);
    using Read = bool (*)(const void*, const uint8_t*, size_t, const uint8_t*, Proof&, Copy, void*);
    static bool Enabled() {
        static const bool enabled=[] {
            const char* mode=std::getenv("TEMP_RECOMP_PALETTE_SNAPSHOT_COMPARE");
            if (!mode || std::string_view(mode)=="1") return true;
            if (std::string_view(mode)=="0") return false;
            throw std::invalid_argument("TEMP_RECOMP_PALETTE_SNAPSHOT_COMPARE must be 0 or 1");
        }();
        return enabled;
    }

    SnapshotCaptureScope(const void* owner, const uint8_t* data, size_t bytes, Read read) noexcept
        : owner_(owner), data_(data), bytes_(bytes), read_(read), previous_(active_) {
        active_ = this;
    }
    SnapshotCaptureScope(const SnapshotCaptureScope&) = delete;
    ~SnapshotCaptureScope() { active_ = previous_; }

    template<class Capture>
    static bool ReuseOrCopy(const uint8_t* data, size_t bytes, const uint8_t* expected,
                            Proof& proof, Capture&& capture) {
        auto* scope = active_;
        if (!scope || data != scope->data_ || bytes != scope->bytes_) {
            proof.reset();
            capture();
            return false;
        }
        auto action = [&] { return std::forward<Capture>(capture)(); };
        auto call = [](void* context) -> const uint8_t* {
            return (*static_cast<decltype(action)*>(context))();
        };
        return scope->read_(scope->owner_, data, bytes, expected, proof, call, std::addressof(action));
    }

private:
    const void* const owner_;
    const uint8_t* const data_;
    const size_t bytes_;
    const Read read_;
    const SnapshotCaptureScope* const previous_;
    static inline thread_local const SnapshotCaptureScope* active_ = nullptr;
};

} // namespace temp_recomp
