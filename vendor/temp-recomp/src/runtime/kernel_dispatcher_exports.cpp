#include "kernel_dispatcher_exports.h"

#include "core/log.h"
#include "filesystem_services.h"
#include "guest_dispatch.h"
#include "guest_memory.h"
#include "kernel_exports.h"
#include "kernel_object_services.h"
#include "kernel_status.h"
#include "kernel_thread.h"

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "kernel/signal_input_capture.h"
#endif

namespace kernel {

#include "kernel/dispatcher_exports.inc"

}  // namespace kernel
