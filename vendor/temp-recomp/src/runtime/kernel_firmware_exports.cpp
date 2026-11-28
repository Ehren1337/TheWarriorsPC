#include "core/log.h"
#include "guest_backing_lease.h"
#include "kernel_boot_data.h"
#include "kernel_exports.h"
#include "kernel_firmware_host.h"
#include "shutdown_state.h"

#include "../storage/persisted_launch_page.h"

namespace kernel {

#include "kernel/firmware_exports.inc"

}  // namespace kernel
