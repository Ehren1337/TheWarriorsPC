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
#pragma once
#include "frame_pause.h"
#include "guest_dispatch.h"
#include "kernel_export_abi.h"

// stdcall export: the body returns eax, the wrapper pops the arguments
#define KERNEL_EXPORT(ord, name, nargs)                                                                   \
    static uint32_t kimpl_##name(X86Context& ctx, const ::kernel::Args& a);                              \
    static void kentry_##name(X86Context& ctx, uint8_t*) {                                               \
        const ::temp_recomp::FramePause::GuestEntry entry;                                               \
        ::kernel::Args args{ctx};                                                                        \
        uint32_t r = kimpl_##name(ctx, args);                                                            \
        ::kernel::Return(ctx, r, nargs);                                                                 \
    }                                                                                                    \
    static const bool kreg_##name = (::kernel::RegisterExport(ord, #name, kentry_##name), true);         \
    static uint32_t kimpl_##name([[maybe_unused]] X86Context& ctx, [[maybe_unused]] const ::kernel::Args& a)

// fastcall export: arguments in ecx and edx, no stack arguments
#define KERNEL_FASTCALL(ord, name)                                                                        \
    static uint32_t kimpl_##name(X86Context& ctx);                                                       \
    static void kentry_##name(X86Context& ctx, uint8_t*) {                                               \
        const ::temp_recomp::FramePause::GuestEntry entry;                                               \
        uint32_t r = kimpl_##name(ctx);                                                                  \
        ::kernel::Return(ctx, r, 0);                                                                     \
    }                                                                                                    \
    static const bool kreg_##name = (::kernel::RegisterExport(ord, #name, kentry_##name), true);         \
    static uint32_t kimpl_##name([[maybe_unused]] X86Context& ctx)

// kernel variable exported by address
#define KERNEL_DATA(ord, name, size) \
    static const uint32_t kdata_##name = ::kernel::RegisterData(ord, #name, size)
