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
#include <chrono>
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
#include "../guest_memory.h"
#include "../kernel_firmware_host.h"
#include "../kernel_object_services.h"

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
bool g_poller = false;

void UpdatePorts() {
    std::lock_guard<std::mutex> lock(g_ports_lock);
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

HLE_STDCALL(XInitDevices, 2) {
    XDK_REQUIRE("xapi", XDK_KEY(XPP_Current), XDK_KEY(XPP_Changed), XDK_KEY(XPP_Previous), XDK_DATA(XPP_GamepadType));
    W32(kGamepadType + XDK_XPP_Current, 0);
    W32(kGamepadType + XDK_XPP_Changed, 0);
    W32(kGamepadType + XDK_XPP_Previous, 0);
    if constexpr (HAS_XPP_MemoryUnitType != 0) {  // titles without memory unit support have no record
        W32(kMemoryUnitType + XDK_XPP_Current, 0);
        W32(kMemoryUnitType + XDK_XPP_Changed, 0);
        W32(kMemoryUnitType + XDK_XPP_Previous, 0);
    }
    UpdatePorts();
    if (!g_poller) {
        g_poller = true;
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                UpdatePorts();
            }
        }).detach();
    }
    return 0;
}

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
    std::lock_guard<std::mutex> lock(g_ports_lock);
    g_handles.erase(a[0]);
    mem::FreeSystem(a[0]);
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

HLE_STDCALL(XInputSetState, 2) {
    uint32_t port;
    {
        std::lock_guard<std::mutex> lock(g_ports_lock);
        auto it = g_handles.find(a[0]);
        if (it == g_handles.end()) return 6;
        port = it->second.port;
    }
    uint32_t fb = a[1];
    if constexpr(XDK_Xapi_InputVersion==3911){
        // Original output report envelope: ID0 followed by four motor bytes.
        *static_cast<uint8_t*>(HostPtr(fb+64))=0;
        *static_cast<uint8_t*>(HostPtr(fb+65))=6;
        if(!input::Poll(int(port)).connected){W32(fb,1167);return 1167;}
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
    if (ImageExe(path)) {
        GUEST_ORIG(XLaunchNewImageA)(ctx, base);
        return;
    }
    LOGW("xapi: launch of %s refused, it is not recompiled", path.c_str());
    Return(ctx, 2, 2);  // ERROR_FILE_NOT_FOUND
}
