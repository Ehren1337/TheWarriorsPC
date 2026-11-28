// Compiler-emitted regions contain only strictly recognized producer calls and
// bounded preparation. No per-call ABI, admission or ordering checks are removed.
#pragma once
#include "producer_batch_lease.h"
#include <optional>
#include <cstdint>
namespace d3d {
std::recursive_mutex& Lock();
unsigned NativeAttributeBatchPolicy();
bool NativeAttributeBatchesEnabled();
void RecordNativeAttributeBatch(uint32_t site,uint32_t planned_calls);
class NativeAttributeBatch {
public:
    NativeAttributeBatch(uint32_t site=0,uint32_t planned_calls=0){const unsigned policy=NativeAttributeBatchPolicy();if(policy&1){lease_.emplace(Lock(),true);if((policy&2)&&planned_calls)RecordNativeAttributeBatch(site,planned_calls);}}
    NativeAttributeBatch(const NativeAttributeBatch&)=delete;
    NativeAttributeBatch& operator=(const NativeAttributeBatch&)=delete;
private:
    std::optional<temp_recomp::ProducerBatchLease<std::recursive_mutex>> lease_;
};
} // namespace d3d
