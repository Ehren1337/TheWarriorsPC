#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace temp_recomp {

// Match the exact descriptor bytes supplied by the caller. The digest selects
// a bucket and does not identify a pipeline. The caller initializes all bytes.
template<class Descriptor>
class PipelineCacheKey {
    static_assert(std::is_trivially_copyable_v<Descriptor>);
    uint64_t digest_;
    std::array<std::byte, sizeof(Descriptor)> bytes_;

public:
    struct View {
        const Descriptor& descriptor;
        uint64_t digest;
    };

    explicit PipelineCacheKey(View view) noexcept : digest_(view.digest) {
        std::memcpy(bytes_.data(), &view.descriptor, bytes_.size());
    }

    bool operator==(const PipelineCacheKey& other) const noexcept {
        return digest_ == other.digest_ && std::memcmp(bytes_.data(), other.bytes_.data(), bytes_.size()) == 0;
    }

    struct Hash {
        using is_transparent = void;

        size_t operator()(const PipelineCacheKey& key) const noexcept { return size_t(key.digest_); }
        size_t operator()(View view) const noexcept { return size_t(view.digest); }
    };

    struct Equal {
        using is_transparent = void;

        bool operator()(const PipelineCacheKey& left, const PipelineCacheKey& right) const noexcept {
            return left == right;
        }

        bool operator()(const PipelineCacheKey& key, View view) const noexcept {
            return key.digest_ == view.digest &&
                   std::memcmp(key.bytes_.data(), &view.descriptor, key.bytes_.size()) == 0;
        }

        bool operator()(View view, const PipelineCacheKey& key) const noexcept { return (*this)(key, view); }
    };
};

} // namespace temp_recomp
