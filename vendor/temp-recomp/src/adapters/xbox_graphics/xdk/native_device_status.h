#pragma once
// What generated code calls at a recognized hardware-register idiom (src/analysis/native_device_io.h).
#include "native_device_progress.h"
#include <cstdint>
namespace d3d {
gpu::DeviceProgress ReadNativeDeviceProgress(uint32_t device);
void PresentFramebufferOffset(uint32_t physical);
uint32_t NativeCacheRequestStatus(uint32_t register_base);
void CompleteNativeCacheRequest(uint32_t register_base, uint32_t request);
// The display driver's HDTV pixel clock and the latch bit that applies it.
void NativeHdtvClock(uint32_t register_base, uint32_t word);
uint32_t NativeHdtvClockLatch(uint32_t register_base);
void SetNativeHdtvClockLatch(uint32_t register_base, uint32_t latch);
}
