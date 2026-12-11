// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <cstdint>

namespace kernel {

bool TryNativeByteSum(uint8_t* base, uint32_t& cursor, uint32_t& total,
                      uint32_t& remaining, uint32_t& value, uint32_t& carry);

} // namespace kernel
