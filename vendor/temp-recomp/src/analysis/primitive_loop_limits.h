// One descriptor budget shared by offline admission and native execution.
#pragma once
#include <cstddef>
namespace temp_recomp {
inline constexpr std::size_t kPrimitiveMaxFields=64;
inline constexpr std::size_t kPrimitiveMaxSources=4;
// Witnessed scopes may combine saved and frame roots;older modes keep their budgets.
inline constexpr std::size_t kPrimitiveMaxWitnessSources=8;
inline constexpr std::size_t kPrimitiveMaxWitnessSchedules=16;
inline constexpr std::size_t kPrimitiveMaxGlobals=7;
inline constexpr std::size_t kPrimitiveMaxSchedules=8;
inline constexpr std::size_t kPrimitiveMaxCalls=16;
} // namespace temp_recomp
