#pragma once
#include <array>
#include "kernel/shutdown.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/memory.h"
#include "../../../../src/runtime/kernel_object.h"
#include "../../../../src/runtime/guest_kernel_memory.h"
#include "../../../../src/runtime/guest_dispatch.h"
#include "../../../../src/runtime/kernel_status.h"
#include "../../../../src/runtime/kernel_thread.h"
#include "../../../../src/runtime/kernel_object_services.h"
#include "../../../../src/runtime/kernel_export_abi.h"
#include "../../../../src/runtime/filesystem_services.h"
#include "../../../../src/runtime/kernel_boot_data.h"
#include "../../../../src/runtime/kernel_lifecycle.h"

namespace kernel {

// boot
[[noreturn]] void Shutdown(int code);
// the executable recompiled from an Xbox image path (D:\\default.xbe), null when there is none
const char* ImageExe(std::string xbe_path);
[[noreturn]] void Relaunch(const char* exe, std::string_view page);
extern std::string g_launch_file;
// The display a title keeps up through a quick reboot (D3DDevice_PersistDisplay): its front buffer is copied in
// memory and goes to a file beside launch.bin when the reboot happens, and the next instance finds it as a surface at AvGetSavedDataAddress.
void SavePersistedDisplay(uint32_t common, uint32_t format, uint32_t size, const void* pixels, uint32_t bytes);
uint32_t SavedDataAddress();
void SetSavedDataAddress(uint32_t surface);
// one bit of note carried with the kept display to the next instance
void MarkPersistedDisplay();
bool KeptDisplayMarked();
// the path of the picture the title last showed, raw guest string with its terminator, carried along too
void SetShownPicture(std::string path);
const std::string& KeptPicture();
bool NativeSemaphoreCallbackServicesOriginal();

}  // namespace kernel
