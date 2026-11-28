#pragma once

#include "core/host_memory_writes.h"
#include "host_write_exclusion.h"

namespace temp_recomp {

// Keep bounded host accesses enrolled when page-epoch observation is disabled.
// The ordinary comparison and source-version rules stay in HostWriteService.
class NativeHostAccess final : public HostWriteService {
public:
    explicit NativeHostAccess(HostWriteExclusion& gate)
        : gate_(gate), native_stores_(gate), host_io_(*this) {}

    HostWriteLease Begin(void* destination, size_t bytes) override {
        auto access = gate_.Begin(destination, bytes);
        return access ? HostWriteLease::Own(std::move(access)) : HostWriteLease{};
    }

private:
    HostWriteExclusion& gate_;
    HostWriteExclusion::Binding native_stores_;
    HostWriteBinding host_io_;
};

} // namespace temp_recomp
