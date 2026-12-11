#include "kernel_boot_data.h"

#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "guest_time.h"
#include "kernel_exports.h"
#include "xbox_retail_public_key.h"
#include "kernel_object_services.h"
#include "kernel_status.h"
#include "shutdown_state.h"

namespace kernel {

#include "kernel/boot_data.inc"

}  // namespace kernel
