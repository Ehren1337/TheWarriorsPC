#pragma once

#include "xbe_boot.h"

namespace kernel {

// Set during boot before the host publishes bindings or launches guest code.
extern const xbe::RuntimeImage* g_image;

temp_recomp::XbeBootResult StartKernelImage(temp_recomp::XbeImageBytes bytes, uint32_t entry,
                                          const temp_recomp::XbeBootHost& host, void* context);

}  // namespace kernel
