#pragma once

#include <cstdint>
#include <filesystem>

namespace temp_recomp::storage {

struct VolumeSpace {
    static constexpr std::uint32_t sectors_per_unit = 32;
    static constexpr std::uint32_t bytes_per_sector = 512;
    static constexpr std::uint32_t bytes_per_unit = sectors_per_unit * bytes_per_sector;
    std::uint64_t capacity_units;
    std::uint64_t caller_available_units;
    std::uint64_t free_units;
};

inline VolumeSpace HostVolumeSpace(const std::filesystem::path& path, std::error_code& error) {
    const auto info = std::filesystem::space(path, error);
    if (error) return {};
    constexpr auto unknown = static_cast<std::uintmax_t>(-1);
    if (info.capacity == unknown || info.available == unknown || info.free == unknown) {
        error = std::make_error_code(std::errc::io_error);
        return {};
    }
    return {info.capacity / VolumeSpace::bytes_per_unit,
            info.available / VolumeSpace::bytes_per_unit,
            info.free / VolumeSpace::bytes_per_unit};
}

inline VolumeSpace ImageVolumeSpace(const std::filesystem::path& path, std::error_code& error) {
    const auto bytes = std::filesystem::file_size(path, error);
    if (error) return {};
    constexpr auto unit = VolumeSpace::bytes_per_unit;
    // The read-only medium includes its final partial allocation unit.
    return {bytes / unit + (bytes % unit != 0), 0, 0};
}

} // namespace temp_recomp::storage
