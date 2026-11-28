#include "core/host_memory_writes.h"
#include "guest_backing_lease.h"
#include "guest_memory.h"
#include "kernel_exports.h"

#include <algorithm>
#include <bit>
#include <new>
#include <span>
#include <vector>

namespace kernel {

#include "kernel/modexp_exports.inc"

}  // namespace kernel
