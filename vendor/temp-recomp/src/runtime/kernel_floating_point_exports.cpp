#include "guest_floating_point_scopes.h"
#include "kernel_status.h"

#include "guest_backing_lease.h"
#include "guest_memory.h"
#include "guest_stack_access.h"
#include "kernel_exports.h"

#include <windows.h>

namespace kernel {
#include "kernel/floating_point_exports.inc"
} // namespace kernel
