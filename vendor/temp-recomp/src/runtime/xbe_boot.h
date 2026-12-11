// Adapted from the project's XboxXBERecomp boot implementation. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include "xbe_kernel_imports.h"
#include "xbe_runtime_image.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace temp_recomp {

enum class XbeBootStatus {
    Started,
    MemoryUnavailable,
    InvalidImage,
    WrongEntry,
    InvalidThreadLayout,
    InvalidImports,
    LaunchStateFailed,
    ThreadLaunchFailed,
};

struct XbeBootResult {
    XbeBootStatus status;
    uint32_t code = 0;
    std::string error;
};

struct XbeBootHost {
    bool (*initialize_memory)(void*);
    void (*describe_image)(void*, const xbe::RuntimeImage&);
    std::span<uint8_t> (*reserve_image)(void*, uint32_t base, uint32_t bytes);
    // The reserved import words are held by the boot session through binding.
    void (*publish_image)(void*, const xbe::RuntimeImage&, size_t raw_bytes, size_t retained_bytes);
    void (*initialize_kernel)(void*);
    KernelImportBinding (*resolve_import)(void*, uint32_t ordinal);
    bool (*prepare_launch)(void*, uint32_t missing_imports);
    uint32_t (*launch_entry)(void*, uint32_t entry, uint32_t stack_bytes, uint32_t tls_bytes);
};

// A host starts this before any guest threads run and keeps the session alive
// while the published image is in use. Failed starts stop at the failing step.
class XbeBootSession {
public:
    XbeBootSession() = default;
    XbeBootSession(const XbeBootSession&) = delete;
    XbeBootSession& operator=(const XbeBootSession&) = delete;

    XbeBootResult Start(std::vector<uint8_t> bytes, uint32_t expected_entry, const XbeBootHost& host, void* context,
                        const xbe::RuntimeImage** active_image = nullptr);
    XbeBootResult StartOwned(XbeImageBytes bytes, uint32_t expected_entry, const XbeBootHost& host, void* context,
                            const xbe::RuntimeImage** active_image = nullptr);

private:
    xbe::RuntimeImage image_;
};

} // namespace temp_recomp
