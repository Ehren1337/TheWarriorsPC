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

namespace {

KERNEL_DATA(156, KeTickCount, 4);
KERNEL_DATA(164, LaunchDataPage, 4);
KERNEL_DATA(322, XboxHardwareInfo, 8);
KERNEL_DATA(324, XboxKrnlVersion, 8);
KERNEL_DATA(326, XeImageFileName, 8 + kImageFileNameBytes);
KERNEL_DATA(41, HalDiskModelNumber, 8 + 48);
KERNEL_DATA(42, HalDiskSerialNumber, 8 + 32);
KERNEL_DATA(40, HalDiskCachePartitionCount, 4);
KERNEL_DATA(356, HalBootSMCVideoMode, 4);
KERNEL_DATA(323, XboxHDKey, 16);
KERNEL_DATA(325, XboxSignatureKey, 16);
KERNEL_DATA(353, XboxLANKey, 16);
KERNEL_DATA(354, XboxAlternateSignatureKeys, 16 * 16);
KERNEL_DATA(355, XePublicKeyData, temp_recomp::kXboxRetailPublicKey.size());
KERNEL_DATA(16, ExEventObjectType, 0x20);
KERNEL_DATA(71, IoFileObjectType, 0x20);
KERNEL_DATA(259, PsThreadObjectType, 0x20);
KERNEL_DATA(357, IdexChannelObject, 0x40);
KERNEL_DATA(22, ExMutantObjectType, 0x20);
KERNEL_DATA(30, ExSemaphoreObjectType, 0x20);
KERNEL_DATA(31, ExTimerObjectType, 0x20);
KERNEL_DATA(64, IoCompletionObjectType, 0x20);
KERNEL_DATA(70, IoDeviceObjectType, 0x20);
KERNEL_DATA(240, ObDirectoryObjectType, 0x20);
KERNEL_DATA(249, ObSymbolicLinkObjectType, 0x20);
KERNEL_DATA(88, KdDebuggerEnabled, 4);
KERNEL_DATA(89, KdDebuggerNotPresent, 4);
KERNEL_DATA(120, KeInterruptTime, 12);
KERNEL_DATA(154, KeSystemTime, 12);
KERNEL_DATA(157, KeTimeIncrement, 4);
KERNEL_DATA(321, XboxEEPROMKey, 16);

void PutAnsi(uint32_t str, const char* text) {
    uint32_t buf = str + 8;
    size_t n = std::strlen(text);
    std::memcpy(HostPtr(buf), text, n + 1);
    W16(str, uint16_t(n));
    W16(str + 2, uint16_t(n + 1));
    W32(str + 4, buf);
}

// KSYSTEM_TIME: readers retry until High1Time equals High2Time
void PutSystemTime(uint32_t va, uint64_t t) {
    W32(va + 8, uint32_t(t >> 32));
    W32(va, uint32_t(t));
    W32(va + 4, uint32_t(t >> 32));
}

std::mutex system_time_publication;
int64_t tick_start = 0;  // steady guest time, so a paused title's tick count stands still too
std::mutex clock_worker_lifecycle;
std::jthread clock_worker;

void PublishSystemTime() {
    std::lock_guard lock(system_time_publication);
    PutSystemTime(kdata_KeSystemTime, uint64_t(Now100ns()));
}

uint64_t InterruptTime() {
    return temp_recomp::HostGuestClock::InterruptTime();
}

}  // namespace

uint32_t g_tick_count_va = 0;
uint32_t g_launch_data_page_va = 0;

void InitializeKernelData(std::string_view image_path) {
    StopKernelClock();
    g_tick_count_va = DataAddress(156);
    g_launch_data_page_va = DataAddress(164);
    W32(DataAddress(164), 0);
    uint32_t hw = DataAddress(322);
    W32(hw, 0x00000020);
    G<uint8_t>(hw + 4) = 0xD3;  // GPU revision
    G<uint8_t>(hw + 5) = 0xB1;  // MCP revision
    uint32_t ver = DataAddress(324);
    W16(ver, 1);
    W16(ver + 2, 0);
    W16(ver + 4, 5838);
    W16(ver + 6, 1);
    // XAPI's startup maps D: to the folder of the image it was started from.
    const std::string image_file = std::string(kImageDevice) + "\\" +
                                   std::string(image_path.substr(0, kImageFileNameBytes - sizeof(kImageDevice) - 1));
    PutAnsi(DataAddress(326), image_file.c_str());
    PutAnsi(DataAddress(41), "RECOMP HARD DISK");
    PutAnsi(DataAddress(42), "0000000000000000");
    W32(DataAddress(40), 3);
    W32(DataAddress(356), 0);
    // IDE_CHANNEL_OBJECT DeviceQueue.DeviceListHead, XAPI walks it to cancel file I/O
    uint32_t queue = DataAddress(357) + 0x28;
    W32(queue, queue);
    W32(queue + 4, queue);
    G<uint8_t>(DataAddress(89)) = 1;
    W32(DataAddress(157), 10000);  // 1 ms in 100 ns units
    tick_start = temp_recomp::HostGuestClock::Now();
    InterruptTime(); // Establish the uptime epoch even for call-only consumers.
}

void InitializeKernelPublicKey(bool retail_image) {
    auto* data = HostPtr(kdata_XePublicKeyData);
    const auto& retail_key = temp_recomp::kXboxRetailPublicKey;
    if (retail_image) std::memcpy(data, retail_key.data(), retail_key.size());
    else std::memset(data, 0, retail_key.size());
}

void StartKernelClock(KernelClockImports imports) {
    std::lock_guard lock(clock_worker_lifecycle);
    // Replacing a jthread requests stop and joins its previous worker.
    clock_worker = std::jthread{};
    if (temp_recomp::ShutdownRequested() ||
        (!imports.tick_count && !imports.interrupt_time && !imports.system_time)) return;

    const auto publish = [imports, start = tick_start] {
        if (imports.tick_count) {
            W32(kdata_KeTickCount, uint32_t((temp_recomp::HostGuestClock::Now() - start) / 1000000));
        }
        if (imports.interrupt_time) PutSystemTime(kdata_KeInterruptTime, InterruptTime());
        if (imports.system_time) PublishSystemTime();
    };
    publish();
    clock_worker = std::jthread([publish](std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!stop.stop_requested()) publish();
        }
    });
}

void StopKernelClock() {
    std::lock_guard lock(clock_worker_lifecycle);
    clock_worker = std::jthread{};
}

void InitKernelData() {
    InitializeKernelData();
    StartKernelClock({true, true, true});
}

KERNEL_EXPORT(125, KeQueryInterruptTime, 0) {
    uint64_t t = InterruptTime();
    ctx.edx = uint32_t(t >> 32);
    return uint32_t(t);
}

KERNEL_EXPORT(128, KeQuerySystemTime, 1) {
    W64(a[0], uint64_t(Now100ns()));
    return 0;
}

KERNEL_EXPORT(228, NtSetSystemTime, 2) {
    const uint32_t input = a[0];
    const uint32_t previous_time = a[1];
    if (!input) return kAccessViolation;
    const uint64_t time = R64(input);
    const uint64_t high = time >> 32;
    if (high == 0 || high > 0x20000000) return kInvalidParameter;
    const auto previous = SetSystemTime100ns(int64_t(time), PublishSystemTime);
    if (previous_time) W64(previous_time, uint64_t(previous));
    return kSuccess;
}

KERNEL_EXPORT(126, KeQueryPerformanceCounter, 0) {
    const uint64_t v = temp_recomp::HostGuestClock::PerformanceCounter();
    ctx.edx = uint32_t(v >> 32);
    return uint32_t(v);
}

KERNEL_EXPORT(127, KeQueryPerformanceFrequency, 0) {
    ctx.edx = 0;
    return uint32_t(temp_recomp::kXboxPerformanceFrequency);
}
