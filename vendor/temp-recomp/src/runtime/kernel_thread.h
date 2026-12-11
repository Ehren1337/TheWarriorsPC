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

#include "kernel_object.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <vector>

struct X86Context;

namespace kernel {

// threads
struct Thread : Object {
    uint32_t id = 0;
    uint32_t kpcr = 0, ethread = 0, stack_top = 0, stack_size = 0, tls = 0;
    uint32_t exit_code = 0;
    int priority = 0;
    std::atomic<int> suspend{0};
    std::mutex apc_lock;
    std::condition_variable* dispatcher_wait = nullptr;  // protected by dispatcher lock
    std::deque<std::array<uint32_t, 4>> apcs;  // routine, arg1, arg2, arg3
    std::condition_variable resume_cv;
    X86Context* ctx = nullptr;
    std::atomic<int> cpu_priority{8};  // 1 to 15, for guest_cpu.h
    Thread() : Object(ObjType::Thread) {}
};
using ThreadRef = std::shared_ptr<Thread>;

Thread* Current();
ThreadRef CurrentRef();
void NameHostThread(const char* name);
void PrepareGuestThreads(bool one_processor);  // before the first one starts; ADX titles get one processor anyway
void StartHostThread(const char* name, std::function<void(X86Context&)> fn);
// Own completion explicitly; independent guest stack/TLS with the usual large host stack.
std::shared_future<void> StartManagedHostThread(const char* name, std::function<void(X86Context&)> fn);
X86Context& CurrentContext();
uint32_t LaunchGuestThread(uint32_t stack_size, uint32_t tls_size, uint32_t system_routine, uint32_t start_routine,
                           uint32_t start_context, bool suspended, uint32_t handle_out = 0, uint32_t id_out = 0);
[[noreturn]] void ExitThread(uint32_t code);
void Resume(Thread& t);
uint32_t Suspend(Thread& t);  // previous count; another thread stops at its next kernel wait, delay or yield
void SuspendPoint();           // blocks the current thread while it is suspended
bool RunApcs(Thread& t);
void QueueApc(Thread& t, uint32_t routine, uint32_t a1, uint32_t a2, uint32_t a3);
std::vector<ThreadRef> Threads();
void LogGuestThreads(int words);

}  // namespace kernel
