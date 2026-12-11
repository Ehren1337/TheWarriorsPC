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

KERNEL_EXPORT(151, KeStallExecutionProcessor, 1) {
    auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(a[0]);
    while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
    return 0;
}

KERNEL_EXPORT(99, KeDelayExecutionThread, 3) {
    int64_t interval = int64_t(R64(a[2]));
    bool alertable = a[1] & 0xFF;
    Thread* t = Current();
    if (alertable && t && RunApcs(*t)) return kUserApc;
    // A zero interval yields immediately; no deadline or wall-clock conversion is used.
    int64_t deadline = interval == 0 ? 0 : ToDeadline(interval);
    auto now = [] {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    SuspendPoint();
    if (interval == 0) {
        if (temp_recomp::GuestCpu::Enabled()) temp_recomp::GuestCpu::YieldTurn();
        else std::this_thread::yield();
        return kSuccess;
    }
    if(TryPollingDelay(interval,alertable,deadline))return kSuccess;
    if(TryQueuePollingDelay(ctx,interval,alertable,deadline))return kSuccess;
    TEMP_XBE_ZONE("Native kernel thread delay");
#ifdef TEMP_RECOMP_TRACY
    // Exact guest callsite and requested microseconds, not an inferred stack.
    // High32: return PC; low32: saturated requested delay. Absolute deadlines
    // record remaining time. No guest read/work when this zone is inactive.
    if (___tracy_scoped_zone.IsActive()) {
        const uint64_t us = interval < 0 ? (uint64_t(0)-uint64_t(interval))/10 :
            uint64_t(std::max<int64_t>(deadline-now(),0))/1000;
        ZoneValue((uint64_t(R32(ctx.esp))<<32)|std::min<uint64_t>(us,UINT32_MAX));
    }
#endif
    if (interval > 0) {
        while (!WaitAbsoluteDelay(interval, alertable)) {
            if (alertable && t && RunApcs(*t)) return kUserApc;
        }
        return kSuccess;
    }
    while (now() < deadline) {
        int64_t left = deadline - now();
        {
            [[maybe_unused]] const guest_execution::Park parked;
            // Short nonalertable waits do no guest work between host sleeps.
            // Keep APC polling and saturated or long deadlines on the same path.
            constexpr auto poll_ns = 2'000'000LL;
            constexpr auto one_sleep_max_ns = 1'000'000'000LL;
            const bool one_sleep = !alertable && deadline != INT64_MAX && left <= one_sleep_max_ns;
            std::this_thread::sleep_for(std::chrono::nanoseconds(
                one_sleep ? left : std::min<int64_t>(left, poll_ns)));
        }
        if (alertable && t && RunApcs(*t)) return kUserApc;
    }
    return kSuccess;
}

static int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + int64_t(doe) - 719468;
}

KERNEL_EXPORT(304, RtlTimeFieldsToTime, 2) {
    uint32_t tf = a[0];
    int64_t days = DaysFromCivil(int16_t(R16(tf)), R16(tf + 2), R16(tf + 4));
    int64_t secs = days * 86400 + R16(tf + 6) * 3600 + R16(tf + 8) * 60 + R16(tf + 10);
    int64_t t = (secs + 11644473600ll) * 10000000ll + int64_t(R16(tf + 12)) * 10000;
    W64(a[1], uint64_t(t));
    return 1;
}

KERNEL_EXPORT(305, RtlTimeToTimeFields, 2) {
    int64_t t = int64_t(R64(a[0]));
    int64_t ms = (t / 10000) % 1000;
    int64_t secs = t / 10000000 - 11644473600ll;
    int64_t days = secs >= 0 ? secs / 86400 : (secs - 86399) / 86400;
    int64_t rem = secs - days * 86400;
    // civil from days
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = int64_t(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    y += m <= 2;
    uint32_t tf = a[1];
    W16(tf, uint16_t(y));
    W16(tf + 2, uint16_t(m));
    W16(tf + 4, uint16_t(d));
    W16(tf + 6, uint16_t(rem / 3600));
    W16(tf + 8, uint16_t(rem / 60 % 60));
    W16(tf + 10, uint16_t(rem % 60));
    W16(tf + 12, uint16_t(ms));
    // weekday, 1 Jan 1970 was a Thursday
    W16(tf + 14, uint16_t((days + 4) % 7 < 0 ? (days + 4) % 7 + 7 : (days + 4) % 7));
    return 0;
}
