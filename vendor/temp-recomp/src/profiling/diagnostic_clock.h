#pragma once
#include <chrono>
#include <cstring>
#include <type_traits>

namespace temp_recomp {
template<class Clock>
class AlwaysDiagnosticScope {
    double& output_;
    typename Clock::time_point start_;
public:
    explicit AlwaysDiagnosticScope(double& output) : output_(output), start_(Clock::now()) {}
    ~AlwaysDiagnosticScope() {
        output_ += std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
    }
    AlwaysDiagnosticScope(const AlwaysDiagnosticScope&) = delete;
    AlwaysDiagnosticScope& operator=(const AlwaysDiagnosticScope&) = delete;
};
class DisabledDiagnosticScope {
public:
    explicit DisabledDiagnosticScope(double&) {}
};
template<class Clock, bool Enabled>
using StaticDiagnosticScope = std::conditional_t<Enabled, AlwaysDiagnosticScope<Clock>, DisabledDiagnosticScope>;

template<class Clock, bool Enabled> struct StaticDiagnosticClock;
template<class Clock> struct StaticDiagnosticClock<Clock, true> {
    using Stamp = typename Clock::time_point;
    static Stamp Start() { return Clock::now(); }
    static void Add(double& output, Stamp stamp) {
        output += std::chrono::duration<double, std::milli>(Clock::now() - stamp).count();
    }
};
template<class Clock> struct StaticDiagnosticClock<Clock, false> {
    struct Stamp {};
    static Stamp Start() { return {}; }
    static void Add(double&, Stamp) {}
};

inline bool DiagnosticTimingRequested(bool perf_log, const char* forced) {
    return perf_log || (forced && std::strcmp(forced, "1") == 0);
}

// Owns no clock, allocation or output lifetime. The output must outlive Scope.
// Inactive measurements neither sample the clock nor touch an accumulator.
template<class Clock>
struct DiagnosticClock {
    struct Stamp {
        typename Clock::time_point start{};
        bool enabled = false;
    };
    static Stamp Start(bool enabled) {
        return enabled ? Stamp{Clock::now(), true} : Stamp{};
    }
    static void Add(double& output, Stamp stamp) {
        if (stamp.enabled)
            output += std::chrono::duration<double, std::milli>(Clock::now() - stamp.start).count();
    }
    class Scope {
        double* output_;
        typename Clock::time_point start_{};
    public:
        Scope(double& output, bool enabled) : output_(enabled ? &output : nullptr) {
            if (output_) start_ = Clock::now();
        }
        ~Scope() {
            if (output_)
                *output_ += std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        Scope(Scope&&) = delete;
        Scope& operator=(Scope&&) = delete;
    };
};
} // namespace temp_recomp
