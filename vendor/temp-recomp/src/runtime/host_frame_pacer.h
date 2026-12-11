// Host presentation pacing only. Guest clocks and GPU completion are independent.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif
namespace temp_recomp {

// One lazily created timer per existing pacer. Unsupported or failed timer APIs
// retain the original Sleep(1)/yield path for the rest of this pacer's lifetime.
template<class Api> class FramePacingTimer {
    typename Api::Handle handle_{};
    bool attempted_=false;
    void Drop() noexcept {
        if(handle_){Api::Cancel(handle_);Api::Close(handle_);handle_={};}
    }
public:
    FramePacingTimer()=default;
    ~FramePacingTimer(){Drop();}
    FramePacingTimer(const FramePacingTimer&)=delete;
    FramePacingTimer&operator=(const FramePacingTimer&)=delete;
    bool Ready()const noexcept{return bool(handle_);}
    bool Wait(std::chrono::nanoseconds duration) noexcept {
        if(!attempted_){attempted_=true;handle_=Api::Create();}
        if(!handle_)return false;
        const int64_t ticks=std::max<int64_t>(1,duration.count()/100);
        if(!Api::Arm(handle_,-ticks)||!Api::Wait(handle_)){Drop();return false;}
        return true;
    }
};

// Services permit deterministic deadline/failure checks without real sleeps.
// Production services use the same steady clock and final yield as the old cap.
template<class Services> class HostFramePacer {
    Services services_;
    typename Services::Clock::time_point next_=services_.Now();
public:
    HostFramePacer()=default;
    HostFramePacer(const HostFramePacer&)=delete;
    HostFramePacer&operator=(const HostFramePacer&)=delete;
    auto Target()const noexcept{return next_;}
    bool TimerReady()const noexcept{return services_.TimerReady();}
    // flip: not before this time, the flip the console would show this frame at (none: the epoch)
    void Pace(uint32_t cap,typename Services::Clock::time_point flip={}){
        const auto now=services_.Now();
        if(!cap){next_=now;return;}
        const auto period=std::chrono::nanoseconds(1000000000ull/cap);
        next_+=period;
        if(next_<now-period)next_=now;
        if(flip>next_)next_=flip;
        // Wait on the high-resolution timer until a short tail; if the timer is
        // unavailable or fails, fall back to the original sleep loop.
        bool fallback=false;
        constexpr auto tail=std::chrono::microseconds(400);
        for(;;){
            const auto remaining=std::chrono::duration_cast<std::chrono::nanoseconds>(next_-services_.Now());
            if(remaining<=tail)break;
            if(!services_.TimerWait(remaining-tail)){fallback=true;break;}
        }
        if(fallback)while(services_.Now()+std::chrono::milliseconds(2)<next_)services_.SleepOne();
        while(services_.Now()<next_)services_.YieldThread();
    }
};

#ifdef _WIN32
struct Win32FrameTimerApi {
    using Handle=HANDLE;
    static Handle Create() noexcept {
        return ::CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    }
    static bool Arm(Handle handle,int64_t ticks) noexcept {
        LARGE_INTEGER due;due.QuadPart=ticks;
        return ::SetWaitableTimer(handle,&due,0,nullptr,nullptr,FALSE)!=FALSE;
    }
    static bool Wait(Handle handle) noexcept{return ::WaitForSingleObject(handle,INFINITE)==WAIT_OBJECT_0;}
    static void Cancel(Handle handle) noexcept{::CancelWaitableTimer(handle);}
    static void Close(Handle handle) noexcept{::CloseHandle(handle);}
};
struct Win32FramePacingServices {
    using Clock=std::chrono::steady_clock;
    FramePacingTimer<Win32FrameTimerApi> timer;
    auto Now()const noexcept{return Clock::now();}
    void SleepOne()const noexcept{::Sleep(1);}
    void YieldThread()const noexcept{std::this_thread::yield();}
    bool TimerWait(std::chrono::nanoseconds duration)noexcept{return timer.Wait(duration);}
    bool TimerReady()const noexcept{return timer.Ready();}
};
using Win32HostFramePacer=HostFramePacer<Win32FramePacingServices>;
#endif
} // namespace temp_recomp
