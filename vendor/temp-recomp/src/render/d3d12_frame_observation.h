// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <d3d12.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

// Diagnostic only. Capture on the presentation owner and write once at
// shutdown, outside the measured interval. Timing uses raw QPC ticks.
class D3D12FrameObservation {
public:
    struct Frame {
        uint64_t sequence = 0, begin = 0, submitted = 0, present_start = 0;
        uint64_t presented = 0, reset = 0;
        HRESULT status = S_OK;
    };

private:
    struct Resources {
        uint64_t begin = 0, end = 0, frame = 0;
        uint64_t cpu_100ns = 0, render_cpu_100ns = 0;
        uint64_t private_bytes = 0, working_set = 0;
        uint64_t local = 0, nonlocal = 0, local_budget = 0;
        unsigned valid = 0;
    };
    static constexpr size_t kMaxFrames = 8192;
    static constexpr size_t kMaxResourceSamples = 300;
    std::vector<Frame> frames_;
    std::vector<Resources> resources_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    HANDLE output_ = INVALID_HANDLE_VALUE;
    uint64_t origin_ = 0, frequency_ = 0, first_ = 0, next_resource_ = 0;
    bool truncated_ = false;

    static uint64_t Time(FILETIME time) noexcept {
        return (uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    }

    void SampleResources(const Frame& frame) noexcept {
        if (frame.presented < next_resource_ || resources_.size() == kMaxResourceSamples) return;
        next_resource_ = frame.presented + frequency_;
        Resources result;
        result.begin = Now();
        result.frame = frame.sequence;
        const auto process = GetCurrentProcess();
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
            result.working_set = counters.WorkingSetSize;
            result.private_bytes = counters.PrivateUsage;
            result.valid |= 1;
        }
        FILETIME creation, exit, kernel, user;
        if (GetProcessTimes(process, &creation, &exit, &kernel, &user)) {
            result.cpu_100ns = Time(kernel) + Time(user);
            result.valid |= 2;
        }
        if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) {
            result.render_cpu_100ns = Time(kernel) + Time(user);
            result.valid |= 4;
        }
        if (adapter_) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                result.local = info.CurrentUsage;
                result.local_budget = info.Budget;
                result.valid |= 8;
            }
            if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &info))) {
                result.nonlocal = info.CurrentUsage;
                result.valid |= 16;
            }
        }
        result.end = Now();
        resources_.push_back(result);
    }

    bool Save() const {
        std::ostringstream text;
        text << "qpc," << frequency_ << ',' << origin_ << '\n';
        text << "frame,sequence,begin,submitted,present_start,presented,reset,status\n";
        for (const auto& frame : frames_)
            text << "frame," << frame.sequence << ',' << frame.begin << ',' << frame.submitted << ','
                 << frame.present_start << ',' << frame.presented << ',' << frame.reset << ',' << uint32_t(frame.status) << '\n';
        text << "sample,sequence,begin,end,valid,cpu_100ns,render_cpu_100ns,private_bytes,working_set,local,nonlocal,local_budget\n";
        for (const auto& value : resources_)
            text << "sample," << value.frame << ',' << value.begin << ',' << value.end << ',' << value.valid << ','
                 << value.cpu_100ns << ',' << value.render_cpu_100ns << ',' << value.private_bytes << ',' << value.working_set
                 << ',' << value.local << ',' << value.nonlocal << ',' << value.local_budget << '\n';
        text << "end," << frames_.size() << ',' << resources_.size() << ',' << truncated_ << '\n';
        const auto bytes = std::move(text).str();
        const auto length = static_cast<DWORD>(bytes.size());
        DWORD written = 0;
        return WriteFile(output_, bytes.data(), length, &written, nullptr) && written == length;
    }

public:
    static uint64_t Now() noexcept {
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        return uint64_t(ticks.QuadPart);
    }

    static std::unique_ptr<D3D12FrameObservation> Open(IDXGIFactory4& factory, ID3D12Device& device) noexcept {
        const auto* option = _wgetenv(L"TEMP_RECOMP_FRAME_OBSERVATION");
        if (!option || !*option) return {};
        try {
            if (!std::filesystem::path(option).is_absolute()) throw std::invalid_argument("Expected absolute observation path");
            unsigned long delay = 0;
            if (const auto* value = _wgetenv(L"TEMP_RECOMP_FRAME_OBSERVATION_DELAY")) {
                wchar_t* end = nullptr;
                delay = std::wcstoul(value, &end, 10);
                if (end == value || *end || delay > 300) throw std::invalid_argument("Invalid observation delay");
            }
            auto result = std::make_unique<D3D12FrameObservation>();
            result->frames_.reserve(kMaxFrames);
            result->resources_.reserve(kMaxResourceSamples);
            LARGE_INTEGER frequency{};
            if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
                throw std::runtime_error("Performance counter unavailable");
            if (device.GetNodeCount() == 1)
                (void)factory.EnumAdapterByLuid(device.GetAdapterLuid(), IID_PPV_ARGS(&result->adapter_));
            result->output_ = CreateFileW(option, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (result->output_ == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not create frame observation output");
            result->origin_ = Now();
            result->frequency_ = uint64_t(frequency.QuadPart);
            result->first_ = result->origin_ + delay * result->frequency_;
            return result;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Frame observation unavailable: %s\n", error.what());
            return {};
        }
    }

    ~D3D12FrameObservation() {
        if (output_ == INVALID_HANDLE_VALUE) return;
        try {
            if (!Save()) std::fputs("Could not save frame observation\n", stderr);
        } catch (...) {
            std::fputs("Could not save frame observation\n", stderr);
        }
        CloseHandle(output_);
    }

    uint64_t Begin() noexcept {
        const auto tick = Now();
        if (tick < first_) return 0;
        if (frames_.size() == kMaxFrames) {
            truncated_ = true;
            return 0;
        }
        return tick;
    }

    void Record(Frame frame) noexcept {
        frames_.push_back(frame);
        SampleResources(frame);
    }
};

} // namespace temp_recomp
