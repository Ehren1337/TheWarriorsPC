#pragma once

namespace temp_recomp {

// Borrowed admission hook. Its owner outlives both execution domains. The hook
// resolves bounded memory writes before access and may not enter either domain
// recursively or call guest code, the renderer, or host I/O.
struct DeferredAccessObserver {
    using Resolve = void (*)(void*) noexcept;
    Resolve resolve;
    void* context;

    void BeforeAccess() const noexcept { resolve(context); }
};

} // namespace temp_recomp
