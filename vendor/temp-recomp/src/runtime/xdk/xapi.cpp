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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/xapi.cpp.
// XAPI functions that talk to hardware: controller ports and the hard disk cache partition
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "xdk/hle.h"
#include "layout.h"
#include "../core/input.h"
#include "../core/log.h"
#include "../filesystem_services.h"
#include "../guest_cpu.h"
#include "../guest_fibers.h"
#include "../guest_memory.h"
#include "../kernel_firmware_host.h"
#include "../kernel_object_services.h"
#include "../kernel_thread.h"
#include "../shutdown_state.h"

using namespace kernel;

#ifndef HAS_Xapi_SetLastError
#define HAS_Xapi_SetLastError 0
#define SYM_Xapi_SetLastError 00000000
#endif

#ifndef XDK_Xapi_InputVersion
#define XDK_Xapi_InputVersion 0
#endif

#ifndef XDK_Xapi_UtilityMountVersion
#define XDK_Xapi_UtilityMountVersion 0
#endif
#ifndef HAS_Xapi_SetLastNTError
#define HAS_Xapi_SetLastNTError 0
#define SYM_Xapi_SetLastNTError 00000000
#endif

namespace {

// XPP device type records: CurrentConnected, ChangeConnected, PreviousConnected
constexpr uint32_t kGamepadType = SYM(XPP_GamepadType);
constexpr uint32_t kMemoryUnitType = SYM(XPP_MemoryUnitType);

std::mutex g_ports_lock;
std::mutex g_poller_stop_lock;
std::condition_variable_any g_ports_wake;
std::jthread g_poller;
// From XInitDevices until the poller has reported the controllers already plugged in.
std::atomic<bool> g_enumerating{false};

void UpdatePortsLocked() {
    uint32_t cur = 0;
    for (int p = 0; p < 4; p++)
        if (input::Poll(p).connected) cur |= 1u << p;
    uint32_t old = R32(kGamepadType + XDK_XPP_Current);
    if (cur != old) {
        W32(kGamepadType + XDK_XPP_Changed, R32(kGamepadType + XDK_XPP_Changed) | (cur ^ old));
        W32(kGamepadType + XDK_XPP_Current, cur);
        LOGI("xapi: controller ports now %X", cur);
    }
}

void StopPolling() {
    std::lock_guard stop_lock(g_poller_stop_lock);
    std::jthread stopping;
    {
        std::lock_guard lock(g_ports_lock);
        g_poller.request_stop();
        stopping = std::move(g_poller);
    }
    // The worker reacquires the ports lock before it exits.
    if (stopping.joinable()) stopping.join();
}

struct Handle {
    uint32_t port;
    uint32_t packet;
    input::Pad last;
    uint64_t generation;
};
std::unordered_map<uint32_t, Handle> g_handles;
uint64_t g_next_handle_generation = 0;

void SetInputError(X86Context&ctx,uint32_t error){
    if constexpr(XDK_Xapi_InputVersion==3911){
        if constexpr(!HAS_Xapi_SetLastError)
            throw std::logic_error("Older input requires its reviewed original last-error helper");
        kernel::CallGuest(ctx,SYM(Xapi_SetLastError),&error,1);
    }
}

void WritePadState(uint32_t s,uint32_t packet,const input::Pad&p){
    W32(s,packet);
    W16(s+4,p.buttons);
    std::memcpy(HostPtr(s+6),p.analog,8);
    W16(s+14,uint16_t(p.lx));W16(s+16,uint16_t(p.ly));
    W16(s+18,uint16_t(p.rx));W16(s+20,uint16_t(p.ry));
}


}  // namespace

void input::StopPortPolling() { StopPolling(); }

// The Xbox's single processor for all guest threads. CRI's ADX middleware locks by raising the caller's priority
// above all other threads (ADXM_Lock); a title can ask for it too (GameInfo::one_guest_processor).
void kernel::PrepareGuestThreads(bool one_processor) {
#if HAS_ADXM_Lock && HAS_ADXM_Unlock
    one_processor = true;
#endif
    if (!one_processor) return;
    std::vector<uint64_t> functions;
    for (X86Func* function : dispatch::HostFunctions()) functions.push_back(reinterpret_cast<uint64_t>(function));
    temp_recomp::GuestCpu::Enable(std::move(functions));
    LOGR("threads: one guest processor");
}

HLE_STDCALL(XMountUtilityDrive, 1) {
    if constexpr (XDK_Xapi_UtilityMountVersion == 3911) {
        if constexpr (!HAS_Xapi_SetLastNTError)
            throw std::logic_error("Older utility mount requires its reviewed original last-error helper");
        const auto status = kernel::MountUtilityDrive(a[0] != 0);
        if (int32_t(status) < 0) {
            // The reviewed original maps NTSTATUS and writes this image's TLS
            // record. Do not guess a last-error offset or return fake success.
            kernel::CallGuest(ctx, SYM(Xapi_SetLastNTError), &status, 1);
            return 0;
        }
        return 1;
    }
    CreateSymbolicLink("\\??\\Z:", "\\Device\\Harddisk0\\Partition5");
    return 1;
}

#if HAS_TEMP_XapiMediaCheck
// XAPI's process start asks the DVD drive whether the disc is an authenticated Xbox disc (MODE SENSE page 0x3E) and,
// in later libraries when the certificate asks for it, verifies the disc's signed security sector. When that fails it
// returns to the dashboard and leaves the rest of its start undone: the utility drive, the rating check and the
// libraries' start routines. A disc image has neither the drive's authentication nor that sector; the build checked
// the image's default.xbe instead. What remains is the check that the mounted disc is this title's.
HLE_STDCALL(TEMP_XapiMediaCheck, 0) {
    constexpr uint32_t kUnrecognizedMedia = 0xC0000014;
    const uint32_t title = R32(R32(0x10118) + 8);
    std::vector<uint8_t> xbe;
    if (!ReadGameFile("\\Device\\CdRom0\\default.xbe", xbe) || xbe.size() < 0x120 || std::memcmp(xbe.data(), "XBEH", 4)) {
        LOGW("xapi: the disc has no default.xbe, media check failed");
        return kUnrecognizedMedia;
    }
    uint32_t base, cert, disc_title = 0;
    std::memcpy(&base, &xbe[0x104], 4);
    std::memcpy(&cert, &xbe[0x118], 4);
    if (cert >= base && size_t(cert - base) + 12 <= xbe.size()) std::memcpy(&disc_title, &xbe[cert - base + 8], 4);
    if (disc_title != title) {
        LOGW("xapi: the disc is title %08X, not %08X; media check failed", disc_title, title);
        return kUnrecognizedMedia;
    }
    return 0;
}
#endif

#if HAS_XGetFilePhysicalSortKey
X86_EXTERN_FUNC(GUEST_ORIG(XGetFilePhysicalSortKey));
// The original reads the Xbox file system's own records behind the file object. It still reports a bad handle.
X86_FUNC(GUEST(XGetFilePhysicalSortKey)) {
    uint32_t key;
    if (!kernel::FilePhysicalSortKey(R32(ctx.esp + 4), key)) return GUEST_ORIG(XGetFilePhysicalSortKey)(ctx, base);
    ctx.eax = key;
    ctx.esp += 8;
}
#endif

HLE_STDCALL(XInitDevices, 2) {
    XDK_REQUIRE("xapi", XDK_KEY(XPP_Current), XDK_KEY(XPP_Changed), XDK_KEY(XPP_Previous), XDK_DATA(XPP_GamepadType));
    std::lock_guard lock(g_ports_lock);
    if (temp_recomp::ShutdownRequested()) return 0;
    W32(kGamepadType + XDK_XPP_Current, 0);
    W32(kGamepadType + XDK_XPP_Changed, 0);
    W32(kGamepadType + XDK_XPP_Previous, 0);
    if constexpr (HAS_XPP_MemoryUnitType != 0) {  // titles without memory unit support have no record
        W32(kMemoryUnitType + XDK_XPP_Current, 0);
        W32(kMemoryUnitType + XDK_XPP_Changed, 0);
        W32(kMemoryUnitType + XDK_XPP_Previous, 0);
    }
    // The library starts the USB host controller here and returns. Controllers already plugged in are found, and
    // reported as changes, a moment later. Titles handle that order and may not expect a change before it.
    g_enumerating = true;
    if (!g_poller.joinable()) {
        g_poller = std::jthread([](std::stop_token stop) {
            std::unique_lock lock(g_ports_lock);
            while (!stop.stop_requested()) {
                g_ports_wake.wait_for(lock, stop, std::chrono::milliseconds(250), [] { return false; });
                if (stop.stop_requested() || temp_recomp::ShutdownRequested()) return;
                UpdatePortsLocked();
                g_enumerating = false;
            }
        });
    }
    return 0;
}

#if HAS_XGetDeviceEnumerationStatus
// XDEVICE_ENUMERATION_BUSY (1) while the library's USB driver still looks for the devices attached when it started,
// then XDEVICE_ENUMERATION_IDLE (0). The original reads that driver's state, which XInitDevices above never starts,
// so it was idle at once. Busy lasts until those controllers are reported: titles wait on it before they count them
// (the CDX demo menu asked for a reconnected controller).
HLE_STDCALL(XGetDeviceEnumerationStatus, 0) { return g_enumerating ? 1 : 0; }
#endif

HLE_STDCALL(XInputOpen, 4) {
    uint32_t type = a[0], port = a[1];
    if (type != kGamepadType || port > 3) {
        LOGI("xapi: XInputOpen rejected type=0x%X (want 0x%X) port=%u", type, kGamepadType, port);
        SetInputError(ctx,87);return 0;
    }
    // A driver open cannot produce a handle for an absent controller.
    // Poll outside g_ports_lock: SDL/replay sources have their own locks.
    if (!input::Poll(int(port)).connected){SetInputError(ctx,1167);return 0;}
    std::unique_lock<std::mutex>lock(g_ports_lock,std::defer_lock);
    if constexpr(XDK_Xapi_InputVersion==3911){
        lock.lock();
        for(const auto&[handle,value]:g_handles)
            if(value.port==port){SetInputError(ctx,32);return 0;}
    }
    uint32_t h = mem::AllocSystem(16);
    if (!h){SetInputError(ctx,14);return 0;}
    if(!lock.owns_lock())lock.lock();
    g_handles.insert_or_assign(h, Handle{port, 0, {}, ++g_next_handle_generation});
    LOGI("xapi: XInputOpen port=%u handle=0x%X", port, h);
    return h;
}

HLE_STDCALL(XInputClose, 1) {
    const uint32_t handle = a[0];
    std::lock_guard<std::mutex> lock(g_ports_lock);
    if (g_handles.erase(handle)) mem::FreeSystem(handle);
    return 0;
}

HLE_STDCALL(XInputGetState, 2) {
    const uint32_t handle = a[0];
    uint32_t port;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> lock(g_ports_lock);
        const auto it = g_handles.find(handle);
        if (it == g_handles.end()) return 6;  // ERROR_INVALID_HANDLE
        port = it->second.port;
        generation = it->second.generation;
    }

    const input::Pad p = input::Poll(int(port));
    std::lock_guard<std::mutex> lock(g_ports_lock);
    // Polling can overlap a close or a new open at the same guest address.
    const auto it = g_handles.find(handle);
    if (it == g_handles.end() || it->second.generation != generation)
        return 6;  // ERROR_INVALID_HANDLE
    Handle& h = it->second;
    if (!p.connected) {
        LOG_FIRST(4, "xapi: XInputGetState port=%u not connected", port);
        if constexpr (XDK_Xapi_InputVersion == 3911) {
            // The older library still copies the live handle's cached report.
            WritePadState(a[1], h.packet, h.last);
        }
        return 1167;  // ERROR_DEVICE_NOT_CONNECTED
    }
    const bool buttons_changed = p.buttons != h.last.buttons || std::memcmp(p.analog, h.last.analog, 8) != 0;
    if (!(p == h.last)) h.packet++;
    h.last = p;
    if (buttons_changed)
        LOGI("xapi: XInputGetState port=%u packet=%u wButtons=0x%04X analog=%02X %02X %02X %02X %02X %02X %02X %02X", port,
             h.packet, p.buttons, p.analog[0], p.analog[1], p.analog[2], p.analog[3], p.analog[4], p.analog[5], p.analog[6],
             p.analog[7]);
    else
        LOG_FIRST(2, "xapi: XInputGetState port=%u first state packet=%u wButtons=0x%04X", port, h.packet, p.buttons);
    WritePadState(a[1],h.packet,p);
    return 0;
}

// The port of a handle the title opened, or 4.
[[maybe_unused]] static uint32_t PortOf(uint32_t handle) {
    std::lock_guard<std::mutex> lock(g_ports_lock);
    const auto it = g_handles.find(handle);
    return it == g_handles.end() ? 4 : it->second.port;
}
#if HAS_XInputGetCapabilities
// XINPUT_CAPABILITIES has no padding: subtype, a reserved word, the gamepad inputs and the two motors. Every field
// the controller has is all ones, as in the standard controller's own reply.
HLE_STDCALL(XInputGetCapabilities, 2) {
    const uint32_t port = PortOf(a[0]);
    if (port > 3) return 6;                            // ERROR_INVALID_HANDLE
    if (!input::Poll(int(port)).connected) return 1167;  // ERROR_DEVICE_NOT_CONNECTED
    auto* caps = static_cast<uint8_t*>(HostPtr(a[1]));
    std::memset(caps, 0, 25);
    caps[0] = 1;     // XINPUT_DEVSUBTYPE_GC_GAMEPAD
    caps[3] = 0xff;  // the digital buttons
    std::memset(caps + 5, 0xff, 8 + 8 + 4);
    return 0;
}
#endif
#if HAS_XInputPoll
// Asks the driver for the state the next XInputGetState reads. That call already reads the current one.
HLE_STDCALL(XInputPoll, 1) { return PortOf(a[0]) > 3 ? 6 : 0; }
#endif

HLE_STDCALL(XInputSetState, 2) {
    const uint32_t handle = a[0], fb = a[1];
    uint32_t port;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> lock(g_ports_lock);
        const auto it = g_handles.find(handle);
        if (it == g_handles.end()) return 6;
        port = it->second.port;
        generation = it->second.generation;
    }
    if constexpr (XDK_Xapi_InputVersion == 3911) {
        const bool connected = input::Poll(int(port)).connected;
        std::lock_guard<std::mutex> lock(g_ports_lock);
        const auto it = g_handles.find(handle);
        if (it == g_handles.end() || it->second.generation != generation) return 6;

        // Original output report envelope: ID0 followed by four motor bytes.
        *static_cast<uint8_t*>(HostPtr(fb + 64)) = 0;
        *static_cast<uint8_t*>(HostPtr(fb + 65)) = 6;
        if (!connected) {
            W32(fb, 1167);
            return 1167;
        }
    }
    // XINPUT_FEEDBACK_HEADER is dwStatus, hEvent and 58 reserved bytes, the rumble follows
    input::Rumble(int(port), R16(fb + 66), R16(fb + 68));
    W32(fb, 0);
    if (uint32_t ev = R32(fb + 4))
        if (ObjectRef o = FromHandle(ev)) SetEvent(*o);
    return 997;  // ERROR_IO_PENDING, already complete
}

// A recompiled image launches through the XAPI, then a process restart into its executable; any other
// (the dashboard, updates) is refused and the title stays in its menu.
X86_EXTERN_FUNC(GUEST_ORIG(XLaunchNewImageA));
X86_FUNC(GUEST(XLaunchNewImageA)) {
    std::string path = ReadCString(R32(ctx.esp + 4));
    // The title names the image under its own drive letter; the table names disc paths.
    std::string device_path = path;
    if (path.size() >= 2 && path[1] == ':')
        if (std::string drive = QuerySymbolicLink("\\??\\" + path.substr(0, 2)); !drive.empty())
            device_path = drive + path.substr(2);
    if (ImageExe(device_path)) {
        GUEST_ORIG(XLaunchNewImageA)(ctx, base);
        return;
    }
    LOGW("xapi: launch of %s refused, it is not recompiled", path.c_str());
    Return(ctx, 2, 2);  // ERROR_FILE_NOT_FOUND
}

#if HAS_SwitchToFiber
// The library keeps a fiber in a record: parameter, stack base, stack limit, saved stack pointer. The thread-local
// word naming the running record sits at an offset each title's linker picks, so both are read from the matched body.
namespace {

constexpr uint32_t kFiberStack = 12;             // saved stack pointer in the record
constexpr size_t kFiberHostStack = 16u << 20;    // reserved, committed as used
thread_local temp_recomp::GuestFibers t_fibers;

uint32_t FiberSlot(const X86Context& ctx) {
    constexpr uint32_t code = SYM(SwitchToFiber);
    const uint32_t slot = R32(code + 0x21);
    if (R32(code + 0x2D) != slot) throw std::logic_error("SwitchToFiber names two thread-local words");
    return R32(R32(ctx.fs_base + 4) + R32(R32(code + 2)) * 4) + slot;
}

}  // namespace

// No pause scope: this call does not return until another fiber switches back.
X86_FUNC(GUEST(SwitchToFiber)) {
    (void)base;
    const uint32_t to = R32(ctx.esp + 4), slot = FiberSlot(ctx), from = R32(slot);
    if (!from || !to) x86_trap(ctx, R32(ctx.esp), "SwitchToFiber on a thread that is not a fiber");
    for (uint32_t value : {ctx.ebp, ctx.esi, ctx.edi, ctx.ebx, R32(ctx.fs_base)}) W32(ctx.esp -= 4, value);
    W32(from + kFiberStack, ctx.esp);

    // CreateFiber's first frame: no handler, four zero registers, the start thunk as return address, SwitchToFiber's
    // argument, then the thunk's own frame right below the record. A running fiber keeps its handler chain or has
    // host frames, so only a record whose frame is still in this place and shape is new.
    const uint32_t frame = R32(to + kFiberStack);
    const bool fresh = frame == to - 0x24 && R32(frame) == 0xFFFFFFFF && !R32(frame + 4) && !R32(frame + 8) &&
                       !R32(frame + 12) && !R32(frame + 16) && R32(frame + 20) == R32(to - 8) &&
                       dispatch::Find(R32(to - 8));
    W32(slot, to);
    X86Context* const context = &ctx;
    t_fibers.Switch(from, to, fresh, kFiberHostStack, [context, to] {
        auto& ctx = *context;
        W32(ctx.fs_base, 0xFFFFFFFF);
        ctx.ebx = ctx.edi = ctx.esi = ctx.ebp = 0;
        ctx.esp = to - 8;  // the thunk's return address and argument, as the original return leaves them
        x86_icall(ctx, g_base, R32(to - 8));
    });

    ctx.esp = R32(from + kFiberStack);
    W32(ctx.fs_base, R32(ctx.esp));
    ctx.ebx = R32(ctx.esp + 4);
    ctx.edi = R32(ctx.esp + 8);
    ctx.esi = R32(ctx.esp + 12);
    ctx.ebp = R32(ctx.esp + 16);
    ctx.esp += 20 + 8;
}

#if HAS_DeleteFiber
HLE_WRAP(DeleteFiber, 1) { t_fibers.Forget(a[0]); }
#endif
#endif
