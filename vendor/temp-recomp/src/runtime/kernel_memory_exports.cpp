#include "core/log.h"
#include "guest_memory.h"
#include "guest_virtual_memory_calls.h"
#include "kernel_exports.h"
#include "kernel_status.h"
#include "../profiling/native_trace.h"

namespace kernel {

#include "kernel/memory_exports.inc"

}  // namespace kernel
