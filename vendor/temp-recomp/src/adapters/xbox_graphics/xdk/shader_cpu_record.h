#pragma once
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace xdk {
// Storage shared by version-specific builders, not a shared Xbox record layout.
struct ShaderCpuRecord {
    std::vector<uint32_t> words;
    std::vector<std::pair<uint32_t,std::array<float,4>>> constants;
    uint32_t Flags() const { return words.at(1); }
};
}
