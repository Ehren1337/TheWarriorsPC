# D3D11 backend for Plume

`plume_d3d11.h` exposes a Plume `RenderInterface`, device/resource imports and
native-handle access. Device initialization follows Urbz's original feature-level
11.0/driver selection. No XboxRecomp library or game address is required.
The Xbox adapter routes actual draws and surface copies through this backend
using immediate interop. Existing native shader/material binding, resource
creation and upload/readback helpers retain their prior caches and limits.

Implemented: upload/default/readback buffers; 2D, array and cube textures;
DXBC shaders; vertex/pixel/geometry and compute pipelines; vertex/index/instance
draws; blend/depth/stencil/raster state; descriptors, samplers and push constants;
deferred command submission; whole-resource and region copies; full MSAA resolve;
explicit completion fences; ordered single-device semaphores; a single exposed
backbuffer blt swapchain. Borrowed submissions restore caller context state.

All queues share the D3D11 immediate context. Use one rendering thread or
externally serialize calls, including buffer maps and native-handle access.
Keep layout objects alive while recording, and release recorded commands and
framebuffers before resizing a swapchain. Mapping an upload buffer discards
its previous contents. Readback map/fence waits are explicit synchronization.

Unavailable features reject calls: raytracing, bindless descriptors, device
addresses, explicit memory pools, timestamp pools, specialization constants,
dynamic depth bias, arbitrary component swizzles, triangle fans, 1D/3D textures,
partial clears, buffer/texture placed-footprint copies and region/mode resolves.
Native texture handles let a caller retain its existing optimized upload/readback
helpers. Storage-buffer creation is raw; structured native buffers can be imported.
Shaders must use a flat D3D11 register namespace, not D3D12 register spaces.
Barrier transitions unbind resource roles; rebind descriptors before subsequent draws.

The bounded smoke checks pass on WARP and RTX with the D3D11 debug layer:
exact buffer bytes, exact scissored draw pixels, compute output, zero-copy native
imports, caller-state restoration, semaphore ordering and invalid-input rejection.
They do not establish complete Urbz rendering parity, all swapchain behavior,
cross-platform gameplay or a performance improvement.

Immediate interop borrows the same context, retains already-bound native state,
and executes commands in order without deferred recording/replay or GPU waits.
These command lists must not be submitted to a queue. Native texture copies use
stack wrappers with COM references; no second image allocation or texture cache.
Full GPU-state portability remains separate from this D3D11 interop boundary.
Optional Tracy zones cover draw submission, copies, maps, adapter flushes and
completed Xbox frame flips. CPU spans measure host calls, not GPU execution.
