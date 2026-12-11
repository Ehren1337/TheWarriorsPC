// Emitted only for a fully recognized source tail. The host already owns its
// native swap sequence. Hold serialization through the original cursor publish
// and epilogue; never retain a source pointer or create another image buffer.
#pragma once
#include "../../../runtime/guest_cpu_gate.h"
#include <cstdint>
#include <mutex>
namespace d3d {
class NativePresentationSetup {
public:
    NativePresentationSetup(uint32_t device,uint32_t cursor,uint32_t stack,uint32_t count_offset);
    NativePresentationSetup(const NativePresentationSetup&)=delete;
    NativePresentationSetup& operator=(const NativePresentationSetup&)=delete;
private:
    std::unique_lock<temp_recomp::GuestRecursiveMutex> lock_;
};
} // namespace d3d
