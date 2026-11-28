/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

namespace {
std::mutex g_slist;
}  // namespace

// interlocked, fastcall

KERNEL_FASTCALL(53, InterlockedIncrement) { return uint32_t(__atomic_add_fetch(&G<int32_t>(ctx.ecx), 1, __ATOMIC_SEQ_CST)); }
KERNEL_FASTCALL(52, InterlockedDecrement) { return uint32_t(__atomic_sub_fetch(&G<int32_t>(ctx.ecx), 1, __ATOMIC_SEQ_CST)); }
KERNEL_FASTCALL(54, InterlockedExchange) { return __atomic_exchange_n(&G<uint32_t>(ctx.ecx), ctx.edx, __ATOMIC_SEQ_CST); }
KERNEL_FASTCALL(55, InterlockedExchangeAdd) { return __atomic_fetch_add(&G<uint32_t>(ctx.ecx), ctx.edx, __ATOMIC_SEQ_CST); }

// destination in ecx, exchange in edx, comparand on the stack
static void InterlockedCompareExchangeEntry(X86Context& ctx, uint8_t*) {
    uint32_t expected = R32(ctx.esp + 4);
    __atomic_compare_exchange_n(&G<uint32_t>(ctx.ecx), &expected, ctx.edx, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    Return(ctx, expected, 1);
}
static const bool kreg_InterlockedCompareExchange =
    (RegisterExport(51, "InterlockedCompareExchange", InterlockedCompareExchangeEntry), true);

// SLIST_HEADER: first entry, depth, sequence
KERNEL_FASTCALL(58, InterlockedPushEntrySList) {
    std::lock_guard<std::mutex> lock(g_slist);
    uint32_t head = ctx.ecx, entry = ctx.edx, first = R32(head);
    W32(entry, first);
    W32(head, entry);
    W16(head + 4, uint16_t(R16(head + 4) + 1));
    W16(head + 6, uint16_t(R16(head + 6) + 1));
    return first;
}
KERNEL_FASTCALL(57, InterlockedPopEntrySList) {
    std::lock_guard<std::mutex> lock(g_slist);
    uint32_t head = ctx.ecx, first = R32(head);
    if (first) {
        W32(head, R32(first));
        W16(head + 4, uint16_t(R16(head + 4) - 1));
        W16(head + 6, uint16_t(R16(head + 6) + 1));
    }
    return first;
}
KERNEL_FASTCALL(56, InterlockedFlushSList) {
    std::lock_guard<std::mutex> lock(g_slist);
    uint32_t head = ctx.ecx, first = R32(head);
    W32(head, 0);
    W16(head + 4, 0);
    return first;
}
