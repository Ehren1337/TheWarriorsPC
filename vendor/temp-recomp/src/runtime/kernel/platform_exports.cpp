/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Moved from the project's bundled XboxXBERecomp kernel/xboxkrnl.cpp.
// Native builds link the standalone registration objects. The historical
// entry point can still embed groups it does not link separately.
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <ctime>

#include <windows.h>
#include <bcrypt.h>
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_MODEXP)
#include <new>
#include <span>
#include <vector>
#endif

#include "../app/app.h"
#include "../core/guest_execution_scope.h"
#include "../core/host_memory_writes.h"
#include "../core/profile.h"
#include "../console_sha1.h"
#include "../console_rc4.h"
#include "../core/log.h"
#include "../cpu/x86_ops.h"
#include "../filesystem_services.h"
#include "../guest_memory.h"
#include "../kernel_lifecycle.h"
#include "../kernel_object_services.h"
#include "../kernel_status.h"
#include "../kernel_thread.h"
#include "../kernel_exports.h"
#include "../kernel_display_state.h"
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_IO_COMPLETION)
#include "../kernel_status_error.h"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_DELAY_EXPORTS)
#include "polling_delay.h"
#endif
#include "../kernel_queue_progress.h"
#include "../guest_backing_lease.h"
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_FLOATING_POINT_EXPORTS)
#include "../guest_floating_point_scopes.h"
#include "../guest_stack_access.h"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_IMAGE)
#include "../xbe_kernel_image.h"
#include "../xbe_section_load.h"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_BOOT_DATA)
#include "../guest_time.h"
#include "../kernel_boot_data.h"
#include "../shutdown_state.h"
#include "../xbox_retail_public_key.h"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_MEMORY_EXPORTS)
#include "../guest_virtual_memory_calls.h"
#endif
#include "../kernel_dispatcher_exports.h"
#include "../kernel_thread_exports.h"
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && TEMP_RECOMP_PRODUCER_INPUT_CAPTURE && \
    !defined(TEMP_RECOMP_LINK_KERNEL_DISPATCHER_EXPORTS)
#include "signal_input_capture.h"
#endif

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_FIRMWARE_EXPORTS)
#include "../kernel_firmware_host.h"
#include "../shutdown_state.h"
#include "../kernel_launch_state.h"
#include "../../storage/atomic_file_output.h"
#include "../../storage/persisted_launch_page.h"
#endif

namespace kernel {

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_BOOT_DATA)
#include "boot_data.inc"
#endif

// critical sections

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_CRITICAL_SECTIONS)
#include "critical_section_exports.inc"
#endif

KERNEL_EXPORT(101, KeEnterCriticalRegion, 0) { return 0; }
KERNEL_EXPORT(122, KeLeaveCriticalRegion, 0) { return 0; }

// irql, time

KERNEL_EXPORT(121, KeIsExecutingDpc, 0) { return 0; }

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_DELAY_EXPORTS)
#include "delay_exports.inc"
#endif

// memory

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_MEMORY_EXPORTS)
#include "memory_exports.inc"
#endif

KERNEL_EXPORT(178, MmPersistContiguousMemory, 3) { return 0; }
KERNEL_EXPORT(175, MmLockUnlockBufferPages, 3) { return 0; }
KERNEL_EXPORT(176, MmLockUnlockPhysicalPage, 2) { return 0; }


// returns the end of the claimed block
KERNEL_EXPORT(168, MmClaimGpuInstanceMemory, 2) {
    const uint32_t bytes = a[0];
    const uint32_t address = mem::AllocContiguous(bytes, 0, UINT32_MAX, 0x1000);
    // Callers use the returned end address immediately to derive a GPU pointer.
    if (!address) x86_trap(ctx, R32(ctx.esp), "GPU instance memory allocation failed");
    if (a[1]) W32(a[1], 0);
    return address + bytes;
}

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_IMAGE)
#include "xbe_section_exports.inc"
#endif

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_DISPATCHER_EXPORTS)
#include "dispatcher_exports.inc"
#endif

KERNEL_EXPORT(109, KeInitializeInterrupt, 7) { return 0; }
KERNEL_EXPORT(98, KeConnectInterrupt, 1) { return 1; }
KERNEL_EXPORT(100, KeDisconnectInterrupt, 1) { return 1; }
KERNEL_EXPORT(44, HalGetInterruptVector, 2) {
    if (a[1]) G<uint8_t>(a[1]) = uint8_t(a[0]);
    return a[0] + 0x30;  // PRIMARY_VECTOR_BASE
}
KERNEL_EXPORT(153, KeSynchronizeExecution, 3) { return CallGuest(ctx, a[1], {a[2]}) & 0xFF; }

// threads

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_THREAD_EXPORTS)
#include "thread_exports.inc"
#endif

KERNEL_EXPORT(92, KeAlertResumeThread, 1) { return ResumeThreadFromAddress(a[0]); }

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_IO_COMPLETION)
#include "io_completion_exports.inc"
#endif

KERNEL_EXPORT(144, KeSetDisableBoostThread, 2) { return 0; }

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_FLOATING_POINT_EXPORTS)
#include "floating_point_exports.inc"
#endif

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_STRINGS)
#include "../kernel_string_exports.inc"
#endif



// exceptions, debug, shutdown

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_EXCEPTION_EXPORTS)
#include "exception_exports.inc"
#endif

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_FORMAT_EXPORTS)
#include "format_exports.inc"
#endif

KERNEL_EXPORT(6, DbgBreakPointWithStatus, 1) {
    LOGW("DbgBreakPointWithStatus %08X from %08X", a[0], R32(ctx.esp));
    return 0;
}

KERNEL_EXPORT(264, RtlAssert, 4) {
    LOGE("RtlAssert: %s at %s:%u %s", ReadCString(a[0]).c_str(), ReadCString(a[1]).c_str(), a[2],
         a[3] ? ReadCString(a[3]).c_str() : "");
    return 0;
}

KERNEL_EXPORT(352, RtlRip, 3) {
    LOGE("RtlRip: %s %s %s", a[0] ? ReadCString(a[0]).c_str() : "", a[1] ? ReadCString(a[1]).c_str() : "",
         a[2] ? ReadCString(a[2]).c_str() : "");
    x86_trap(ctx, R32(ctx.esp), "RtlRip");
}

KERNEL_EXPORT(5, DbgBreakPoint, 0) {
    LOGW("DbgBreakPoint from %08X", R32(ctx.esp));
    return 0;
}

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_FIRMWARE_EXPORTS)
#include "firmware_exports.inc"
#endif
KERNEL_EXPORT(47, HalRegisterShutdownNotification, 2) { return 0; }
// the file cache in pages: nothing is cached here, the size only goes back to the title
static uint32_t g_cache_pages = 16;
KERNEL_EXPORT(35, FscGetCacheSize, 0) { return g_cache_pages; }
KERNEL_EXPORT(37, FscSetCacheSize, 1) {
    g_cache_pages = a[0];
    return kSuccess;
}
KERNEL_EXPORT(36, FscInvalidateIdleBlocks, 0) { return kSuccess; }
KERNEL_EXPORT(366, HalWriteSMCScratchRegister, 1) { return 0; }
KERNEL_EXPORT(365, HalEnableSecureTrayEject, 0) { return 0; }
KERNEL_EXPORT(90, IoDismountVolume, 1) { return kSuccess; }
KERNEL_EXPORT(91, IoDismountVolumeByName, 1) { return kSuccess; }
// the settings are fixed, a write changes nothing
KERNEL_EXPORT(29, ExSaveNonVolatileSetting, 4) {
    LOG_FIRST(16, "ExSaveNonVolatileSetting %X ignored", a[0]);
    return kSuccess;
}

// settings and hardware

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_DISPLAY_EXPORTS)
#include "display_exports.inc"
#endif

KERNEL_EXPORT(3, AvSetDisplayMode, 6) { return 0; }
KERNEL_EXPORT(46, HalReadWritePCISpace, 6) {
    if (!(a[5] & 0xFF) && a[3]) std::memset(HostPtr(a[3]), 0, a[4]);
    return 0;
}
KERNEL_EXPORT(252, PhyGetLinkState, 1) { return 0; }
KERNEL_EXPORT(253, PhyInitialize, 2) { return kSuccess; }

// I/O manager, not used by the replaced libraries

KERNEL_EXPORT(65, IoCreateDevice, 6) { return kUnsuccessful; }
KERNEL_EXPORT(74, IoInvalidDeviceRequest, 2) { return 0xC0000010; }  // STATUS_INVALID_DEVICE_REQUEST
KERNEL_EXPORT(62, IoBuildSynchronousFsdRequest, 7) { return 0; }
KERNEL_EXPORT(85, IoSynchronousFsdRequest, 5) { return kUnsuccessful; }
KERNEL_EXPORT(84, IoSynchronousDeviceIoControlRequest, 8) {
    if (a[4] && a[5]) std::memset(HostPtr(a[4]), 0, a[5]);
    if (a[6]) W32(a[6], 0);
    return kUnsuccessful;
}
KERNEL_EXPORT(83, IoStartPacket, 3) { return 0; }
KERNEL_EXPORT(81, IoStartNextPacket, 1) { return 0; }
KERNEL_EXPORT(359, IoMarkIrpMustComplete, 1) { return 0; }
KERNEL_FASTCALL(86, IofCallDriver) { return kUnsuccessful; }
KERNEL_FASTCALL(87, IofCompleteRequest) { return 0; }

// crypto

namespace {

// Crypto callers hold the backing lease while accessing the returned bytes.
uint8_t* FindCryptoGuestBuffer(uint32_t address, uint32_t bytes, bool writable) {
    const uint64_t end = uint64_t(address) + bytes;
    if (!address || end > (uint64_t{1} << 32)) return nullptr;
    constexpr uint32_t read_only = 0x02;
    constexpr uint32_t read_write = 0x04;
    for (uint64_t page = address; page < end; page = (page | (mem::kPage - 1u)) + 1) {
        const uint32_t protection = mem::QueryAddressProtection(uint32_t(page));
        if (protection != read_write && (writable || protection != read_only))
            return nullptr;
    }
    return static_cast<uint8_t*>(HostPtr(address));
}

}  // namespace

#include "des_exports.inc"
#include "verify_signature.inc"

#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_CONSOLE_SHA1)
#include "sha1_exports.inc"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_CONSOLE_RC4)
#include "rc4_exports.inc"
#endif
#if defined(TEMP_RECOMP_EMBED_KERNEL_EXPORTS) && !defined(TEMP_RECOMP_LINK_KERNEL_MODEXP)
#include "modexp_exports.inc"
#endif


}  // namespace kernel
