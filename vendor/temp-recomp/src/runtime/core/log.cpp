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
#include "log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace logx {

static std::mutex g_mutex;
static FILE* g_file = nullptr;
static std::string g_path;
static auto g_start = std::chrono::steady_clock::now();

constexpr int kKeep = 30;

// Quiet logging (release builds during normal play): avoid disk writes on every
// launch. Lines stay in a bounded memory buffer; the log file is only created
// when an error is logged, and then receives the buffered lines first. Any
// diagnostic run keeps the old behavior of writing the file immediately.
constexpr size_t kHeadBytes = 64 * 1024;   // first lines: startup/system info
constexpr size_t kTailBytes = 192 * 1024;  // most recent lines before an error
static bool g_quiet = false;               // buffering; no file opened yet
static bool g_append = false;
static bool g_stderr_console = false;      // stderr is an interactive console
static std::string g_head;
static std::deque<std::string> g_tail;
static size_t g_tail_bytes = 0;
static size_t g_omitted = 0;

static bool EnvSet(const char* name) {
    const char* v = std::getenv(name);
    return v && *v && std::strcmp(v, "0") != 0;
}

// Test drivers and profiling runs read the log file, so they keep it.
static bool DiagnosticRun() {
    return EnvSet("TEMP_RECOMP_LOG_FILE") || EnvSet("TEMP_RECOMP_VERBOSE_LOG") || EnvSet("XBE_PERF") ||
           EnvSet("TEMP_RECOMP_PAD_SCRIPT") || EnvSet("XBE_SYNC_REPORT");
}

static bool StderrIsConsole() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

// Called with g_mutex held.
static void Buffer(const char* line, size_t n) {
    if (g_head.size() + n <= kHeadBytes) {
        g_head.append(line, n);
        return;
    }
    g_tail.emplace_back(line, n);
    g_tail_bytes += n;
    while (g_tail_bytes > kTailBytes && !g_tail.empty()) {
        g_tail_bytes -= g_tail.front().size();
        g_tail.pop_front();
        ++g_omitted;
    }
}

// Called with g_mutex held: the first error makes the buffered log durable.
static void Activate() {
    g_quiet = false;
    g_file = std::fopen(g_path.c_str(), g_append ? "a" : "w");
    char marker[96];
    const int m = g_omitted ? std::snprintf(marker, sizeof(marker), "[... %zu earlier lines omitted ...]\n", g_omitted) : 0;
    for (FILE* out : {g_file, g_stderr_console ? nullptr : stderr}) {
        if (!out) continue;
        std::fwrite(g_head.data(), 1, g_head.size(), out);
        if (m > 0) std::fwrite(marker, 1, size_t(m), out);
        for (const auto& line : g_tail) std::fwrite(line.data(), 1, line.size(), out);
    }
    std::string().swap(g_head);
    std::deque<std::string>().swap(g_tail);
    g_tail_bytes = g_omitted = 0;
}

// the run number of prefix_NNN.log, 0 for another name
static int RunNumber(const fs::path& file, const std::string& prefix) {
    std::string name = file.filename().string();
    if (file.extension() != ".log" || name.size() <= prefix.size() + 1 || name.compare(0, prefix.size() + 1, prefix + "_"))
        return 0;
    return std::atoi(name.c_str() + prefix.size() + 1);
}

void Init(const std::string& dir, const std::string& prefix, bool append) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!kVerbose) {
        g_path = (fs::path(dir) / (prefix + ".log")).string();
        if (DiagnosticRun()) {
            g_file = std::fopen(g_path.c_str(), append ? "a" : "w");
            return;
        }
        g_quiet = true;
        g_append = append;
        g_stderr_console = StderrIsConsole();
        // A fresh launch replaces the previous session's log, as before. Remove
        // it now so a later relaunch cannot append to an unrelated old session.
        // remove() deletes a link itself, never its target.
        if (!append) fs::remove(g_path, ec);
        return;
    }
    std::vector<std::pair<int, fs::path>> runs;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (int n = RunNumber(e.path(), prefix)) runs.emplace_back(n, e.path());
    std::sort(runs.begin(), runs.end());
    for (size_t i = 0; i + kKeep <= runs.size(); i++) fs::remove(runs[i].second, ec);
    char name[256];
    std::snprintf(name, sizeof(name), "%s_%03d.log", prefix.c_str(), runs.empty() ? 1 : runs.back().first + 1);
    g_path = (fs::path(dir) / name).string();
    g_file = std::fopen(g_path.c_str(), "w");
}

const std::string& Path() { return g_path; }

void Write(Level lv, const char* fmt, ...) {
    if (!kVerbose && lv < Level::Error) {
        static const bool requested=[] {const char*v=std::getenv("TEMP_RECOMP_VERBOSE_LOG");return v&&std::strcmp(v,"1")==0;}();
        if(!requested)return;
        // Only optional verbose traffic is bounded; errors/reports retain their
        // normal behavior. Keep release filenames and formatting unchanged.
    }
    char msg[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (!kVerbose && lv < Level::Error) {
        static std::atomic<size_t> used{0};
        const size_t charge=std::strlen(msg)+64;
        const size_t before=used.fetch_add(charge,std::memory_order_relaxed);
        if(before>=2u*1024*1024||charge>2u*1024*1024-before)return;
    }
    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    static const char* names[] = {"debug", "info", "warn", "error", "info"};
    auto tid = std::hash<std::thread::id>()(std::this_thread::get_id()) & 0xFFFF;
    std::lock_guard<std::mutex> lock(g_mutex);
    char line[4300];
    int n = kVerbose ? std::snprintf(line, sizeof(line), "[%9.3f] [%s] [t%04zx] %s\n", t, names[int(lv)], size_t(tid), msg)
                     : std::snprintf(line, sizeof(line), "[%9.3f] %s%s\n", t, lv == Level::Error ? "error: " : "", msg);
    n = std::min(n, int(sizeof(line)) - 1);
    if (g_quiet) {
        if (lv != Level::Error) {
            Buffer(line, size_t(n));
            if (g_stderr_console) std::fwrite(line, 1, size_t(n), stderr);
            return;
        }
        Activate();
    }
    if (g_file) {
        std::fwrite(line, 1, size_t(n), g_file);
        if (lv >= Level::Warn) std::fflush(g_file);
    }
    std::fwrite(line, 1, size_t(n), stderr);
}

void Flush() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) std::fflush(g_file);
}

}  // namespace logx
