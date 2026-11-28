// Conservative native callback contract: full GPU completion, then invocation.
// This is synchronous; asynchronous console callback scheduling remains separate work.
#pragma once
#include <cstdint>
namespace gpu {
template<class Complete, class Invoke>
bool CompleteCallback(uint32_t flags, uint32_t function, uint32_t context, Complete&& complete, Invoke&& invoke) {
    if (flags > 1 || !function) return false;
    if (!complete()) return false;
    invoke(function, context);
    return true;
}
}
