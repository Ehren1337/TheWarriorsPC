#pragma once
#include "../../../runtime/guest_cpu_gate.h"
#include <mutex>

#include "gpu/state.h"

namespace d3d {

// read-only: the XDK entry points write it and mark what they wrote for the render thread (gpu::State::Mark)
const gpu::State& State();
temp_recomp::GuestRecursiveMutex& Lock();
// Stop CPU preparation before the runtime's non-destructor process exit.
void StopShaderPreparation();
void StopGpuCallbacks();

}  // namespace d3d
