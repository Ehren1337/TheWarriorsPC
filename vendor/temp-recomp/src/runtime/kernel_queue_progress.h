#pragma once

#include <cstdint>

struct X86Context;

namespace kernel {

// Bridge between guest critical sections and the recognized queue waits.
bool TryQueuePollingDelay(X86Context& ctx, int64_t interval, bool alertable, int64_t deadline_ns);
void NotifyQueueCriticalProgress(uint32_t critical);
bool TryIdleQueueWait(X86Context& ctx, uint32_t critical);
uint32_t StreamCompletionKey(uint32_t routine, uint32_t context);
void NotifyStreamCompletion(uint32_t key);
bool QueuePollTryEnter(uint32_t critical);
void QueuePollLeave(uint32_t critical);

}  // namespace kernel
