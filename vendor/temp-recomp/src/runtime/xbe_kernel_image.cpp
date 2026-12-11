#include "xbe_kernel_image.h"

#include <utility>

#include "core/log.h"
#include "filesystem_services.h"
#include "guest_memory.h"
#include "kernel_exports.h"
#include "kernel_status.h"
#include "xbe_section_load.h"

namespace kernel {

const xbe::RuntimeImage* g_image = nullptr;
static temp_recomp::XbeBootSession g_boot;

temp_recomp::XbeBootResult StartKernelImage(temp_recomp::XbeImageBytes bytes, uint32_t entry,
                                          const temp_recomp::XbeBootHost& host, void* context) {
    return g_boot.StartOwned(std::move(bytes), entry, host, context, &g_image);
}

#include "kernel/xbe_section_exports.inc"

}  // namespace kernel
