// Native completion: never treat submission, a stale event, or device removal as completion.
#pragma once
// Moved from the bundled runtime/gpu/completion.h, including project updates.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace temp_recomp {

// One auto-reset event per serialized waiter. The caller must finish waiting
// before the event owner is destroyed.
class D3D12FenceEvent {
    HANDLE event_ = nullptr;

public:
    D3D12FenceEvent() = default;
    D3D12FenceEvent(const D3D12FenceEvent&) = delete;
    D3D12FenceEvent& operator=(const D3D12FenceEvent&) = delete;
    ~D3D12FenceEvent() { if (event_) CloseHandle(event_); }

    bool Create() noexcept {
        if (!event_) event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return event_ != nullptr;
    }

    HANDLE Get() const noexcept { return event_; }
    explicit operator bool() const noexcept { return event_ != nullptr; }
};

// Diagnostic only; callers still require the actual fence, never an event alone.
struct GpuCompletionProbe {uint64_t event_waits=0,event_timeouts=0,ready_after_timeout=0,spin_attempts=0,spin_checks=0,spin_completed=0,spin_exhausted=0;};
inline std::optional<DWORD>GpuCompletionProbeInterval(std::wstring_view value){
    if(value.empty()||value==L"0")return 0;
    if(value==L"1")return 1;
    if(value==L"10")return 10;
    return {};
}
inline std::optional<DWORD>GpuCompletionSpinBudget(std::wstring_view value){
    if(value.empty()||value==L"0")return 0;
    if(value==L"100")return 100;
    if(value==L"250")return 250;
    return {};
}
inline HRESULT WaitForGpuCompletion(ID3D12Fence* fence, HANDLE event, uint64_t value, DWORD timeout_ms = 5000,
                                   DWORD probe_ms = 0,GpuCompletionProbe* probe = nullptr,DWORD spin_us = 0) {
    if (!fence || !event || event == INVALID_HANDLE_VALUE || value == std::numeric_limits<uint64_t>::max() || timeout_ms > 60000 || probe_ms > 1000 || spin_us > 250)
        return E_INVALIDARG;
    const auto completed = [&]() { return fence->GetCompletedValue(); };
    uint64_t at = completed();
    if (at == std::numeric_limits<uint64_t>::max()) return DXGI_ERROR_DEVICE_REMOVED;
    if (at >= value) return S_OK;
    if (!timeout_ms) return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
    // Experimental bounded polling of the actual native fence. No event,
    // submission or CPU binding is sufficient to acknowledge completion.
    uint64_t spin_started_ms=0;
    if(spin_us){
        spin_started_ms=GetTickCount64();
        LARGE_INTEGER frequency,start,now;
        if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0||
           frequency.QuadPart>(std::numeric_limits<int64_t>::max()-999999)/spin_us||
           !QueryPerformanceCounter(&start))return E_FAIL;
        const auto ticks=(frequency.QuadPart*spin_us+999999)/1000000;
        if(probe)++probe->spin_attempts;
        for(;;){
            if(!QueryPerformanceCounter(&now))return E_FAIL;
            if(now.QuadPart-start.QuadPart>=ticks)break;
            at=completed();if(probe)++probe->spin_checks;
            if(at==std::numeric_limits<uint64_t>::max())return DXGI_ERROR_DEVICE_REMOVED;
            if(at>=value){if(probe)++probe->spin_completed;return S_OK;}
            YieldProcessor();
        }
        if(probe)++probe->spin_exhausted;
    }
    HRESULT hr = fence->SetEventOnCompletion(value, event);
    if (FAILED(hr)) return hr;
    const uint64_t deadline = (spin_us?spin_started_ms:GetTickCount64()) + timeout_ms;
    bool timed_out=false;
    for (;;) {
        at = completed();
        if (at == std::numeric_limits<uint64_t>::max()) return DXGI_ERROR_DEVICE_REMOVED;
        if (at >= value) {if(probe&&timed_out)++probe->ready_after_timeout;return S_OK;}
        const uint64_t now = GetTickCount64();
        if (now >= deadline) return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        DWORD remaining=DWORD(deadline-now);
        if(probe_ms&&remaining>probe_ms)remaining=probe_ms;
        if(probe)++probe->event_waits;
        DWORD result = WaitForSingleObject(event, remaining);
        timed_out=result==WAIT_TIMEOUT;
        if(probe&&timed_out)++probe->event_timeouts;
        if (result == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
        if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT) return E_FAIL;
        // Re-read the fence even after a signaled event: an older signal is not proof.
    }
}
}
