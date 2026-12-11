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
#include <algorithm>
#include "../runtime/core/host_memory_writes.h"
#include "directory_listing.h"
#include "disc_read_range.h"
#include "host_file_size.h"
#include "host_stream_read.h"
#include "volume_space.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef CreateSymbolicLink // preserve the shared Xbox-facing kernel function name
#include <share.h>
#include <io.h>
#endif

#ifdef TEMP_RECOMP_CHUNK_STORAGE
#include "chunk_mount.h"
#include <optional>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#endif
#include "utility_cache.h"
#include "disc.h"
#include "dev_movie.h"
#include "file_query_information.h"
#include "mount_path.h"
#include "native_host_path.h"

namespace fs = std::filesystem;

namespace kernel {

namespace {
bool TraceAssetIo(){static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_ASSET_IO");return v&&std::strcmp(v,"1")==0;}();return enabled;}

std::mutex g_links_lock;
std::map<std::string, std::string> g_links;    // upper case "\??\D:" -> "\Device\CdRom0"
std::map<std::string, fs::path> g_devices;     // upper case device -> host directory
fs::path g_hdd_root;
constexpr char kCdRom[] = "\\DEVICE\\CDROM0";

#ifdef TEMP_RECOMP_CHUNK_STORAGE
struct RuntimeChunkState {
    std::unique_ptr<temp_recomp::storage::ChunkMount> mount;
    std::string error;
    RuntimeChunkState() {
        const char* source=std::getenv("TEMP_RECOMP_CHUNK_SOURCE_ROOT");
        const char* packs=std::getenv("TEMP_RECOMP_CHUNK_PACK_ROOT");
        if(!source&&!packs)return;
        try {
            if(!source||!packs)throw std::invalid_argument("Both chunk roots are required");
            const char* timings=std::getenv("TEMP_RECOMP_CHUNK_TIMINGS");
            const char* optimized=std::getenv("TEMP_RECOMP_CHUNK_OPTIMIZATIONS");
            const char* ahead=std::getenv("TEMP_RECOMP_CHUNK_READ_AHEAD");
            temp_recomp::storage::ChunkOptions options;
            options.reuse_buffers=options.cache_offsets=!(optimized&&std::strcmp(optimized,"0")==0);
            options.read_ahead=ahead&&std::strcmp(ahead,"1")==0;
            mount=std::make_unique<temp_recomp::storage::ChunkMount>(source,packs,timings&&std::strcmp(timings,"1")==0,options);
            LOGR("native chunked assets: opt-in, %zu files, 64KiB chunks, cache limit 4MiB",mount->Files());
        } catch(const std::exception& e) {error=e.what();}
    }
};
RuntimeChunkState& RuntimeChunks(){static RuntimeChunkState value;return value;}
std::unique_ptr<temp_recomp::storage::ChunkFile> OpenChunked(const fs::path& path) {
    auto& state=RuntimeChunks();if(!state.error.empty())throw std::runtime_error(state.error);
    auto file=state.mount?state.mount->TryOpen(path):nullptr;
    return file;
}
const temp_recomp::storage::ChunkEntry* ChunkInfo(const fs::path& path) {
    auto& state=RuntimeChunks();if(!state.error.empty())throw std::runtime_error(state.error);
    return state.mount?state.mount->Find(path):nullptr;
}
#endif


std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(uint8_t(c)));
    return s;
}

using temp_recomp::storage::ExactHostFileProbe;
using temp_recomp::storage::MatchesFoldedMountPrefix;
using temp_recomp::storage::NormalizeMountPath;

// host lookup that ignores case on file systems that do not
fs::path MatchCase(fs::path dir, std::string_view suffix, fs::file_status* regular_file,
                   ExactHostFileProbe probe) {
#ifdef TEMP_RECOMP_TRACY
    ZoneNamedN(path_resolution, "Native file path resolution", TraceAssetIo());
    if (path_resolution.IsActive()) {
        auto parts = suffix;
        size_t count = 0;
        while (!temp_recomp::storage::TakeHostPathComponent(parts).empty()) ++count;
        ZoneValueV(path_resolution, count);
    }
#endif
    return temp_recomp::storage::ResolveHostPath(std::move(dir), suffix, regular_file, probe);
}

constexpr uint32_t kHostWriteAccess = 0x52000006;
#ifdef _WIN32
bool IsProtectedHostRead(uint32_t access, uint32_t sharing, uint32_t options) noexcept {
    constexpr uint32_t read_access = 0x80000001;
    return (access & read_access) && !(access & kHostWriteAccess) && !(sharing & 2) && !(options & 8);
}
#endif

// A guest read-only handle that denies write sharing can safely use CRT read
// buffering only when the host also excludes writers. Mutable/shared streams
// retain their existing seek/transfer path; do not cache their bytes blindly.
FILE* OpenHostStream(const std::string& host, const char* mode, uint32_t access,
                     uint32_t sharing, uint32_t options, bool& protected_read) {
    protected_read = false;
#ifdef _WIN32
    if (mode[0] == 'r' && IsProtectedHostRead(access, sharing, options)) {
        FILE* fp = _fsopen(host.c_str(), "rb", _SH_DENYWR);
        protected_read = fp != nullptr;
        return fp;  // Never evade a sharing failure by retrying writable.
    }
#endif
    FILE* fp = std::fopen(host.c_str(), mode);
    if (!fp && !(access & kHostWriteAccess) && std::strcmp(mode, "r+b") == 0) fp = std::fopen(host.c_str(), "rb");
    return fp;
}

#ifdef _WIN32
bool MetadataOnlyAccess(uint32_t access) {
    return (access&DELETE)&&!(access&0xD2000007u); // no generic/data read,write,all,maximum
}
uint32_t NativeFileError(DWORD error) {
    switch(error) {
    case ERROR_FILE_NOT_FOUND:return kObjectNameNotFound;
    case ERROR_PATH_NOT_FOUND:return kObjectPathNotFound;
    case ERROR_FILE_EXISTS:case ERROR_ALREADY_EXISTS:return kObjectNameCollision;
    case ERROR_SHARING_VIOLATION:return 0xC0000043u;
    case ERROR_INVALID_PARAMETER:case ERROR_INVALID_NAME:return kInvalidParameter;
    default:return kAccessDenied;
    }
}
HANDLE OpenMetadataHandle(const std::string& host,uint32_t access,uint32_t sharing,bool create) {
    return CreateFileW(fs::path(host).c_str(),access,sharing&7,nullptr,
        create?CREATE_ALWAYS:OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
}
#endif

struct File : Object {
    fs::path host;
    std::string xbox;
    FILE* fp = nullptr;
#ifdef _WIN32
    HANDLE metadata_handle = INVALID_HANDLE_VALUE; // owns DELETE,never grants data I/O
#endif
    bool protected_read = false;  // host denies writers for this read-only guest handle
    bool read_cursor_valid = false;  // touched only while io is held
    bool flush_failed = false;  // a failed stdio flush can discard buffered output
    const bool dir;
    bool delete_on_close = false;
    // FILE_SYNCHRONOUS_IO_ALERT or _NONALERT: only then does a transfer move the file position. An
    // asynchronous handle names each offset and keeps the position it was last set to.
    bool synchronous = true;
    // Asynchronous without the file cache: on the console each read goes to the drive, so the call returns
    // STATUS_PENDING and the status block and event carry the result.
    bool device_queued = false;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    bool packed_checked = false;
    std::unique_ptr<temp_recomp::storage::ChunkFile> packed;
    std::optional<temp_recomp::storage::ChunkEntry> packed_info;
#endif
    uint64_t read_cursor = 0;  // actual FILE position, independent of guest f.pos
    const Disc::Entry* entry = nullptr;  // on the disc image instead of a host path
    uint64_t pos = 0;
    std::mutex io;  // threads sharing a handle: seek and transfer stay together
    File() : File(false) {}
    ~File() override {
#ifdef _WIN32
        if(metadata_handle!=INVALID_HANDLE_VALUE)::CloseHandle(metadata_handle);
#endif
        if (fp) std::fclose(fp);
        if (delete_on_close) {
            std::error_code ec;
            fs::remove(host, ec);
        }
    }
private:
    friend struct DirectoryFile;
    explicit File(bool directory) : Object(ObjType::File), dir(directory) {}
};

struct DirectoryFile final : File {
    DirectoryFile() : File(true) {}

    std::vector<fs::directory_entry> entries;
    std::vector<const Disc::Entry*> disc_entries;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    std::vector<temp_recomp::storage::ChunkEntry> packed_entries;
#endif
    size_t next = 0;
    bool listed = false;
    bool disc_filtered = false;
};

std::shared_ptr<File> MakeFileObject(bool directory) {
    if (directory) return std::make_shared<DirectoryFile>();
    return std::make_shared<File>();
}

// Create options 0x10 FILE_SYNCHRONOUS_IO_ALERT, 0x20 _NONALERT, 0x8 FILE_NO_INTERMEDIATE_BUFFERING
void SetIoMode(File& f, uint32_t options) {
    f.synchronous = (options & 0x30) != 0;
    f.device_queued = !f.dir && !f.synchronous && (options & 0x8);
}

// Caller holds f.io. Flush may discard input buffering on some hosts.
bool FlushStream(File& f) {
    f.read_cursor_valid = false;
    if (f.fp && std::fflush(f.fp) != 0) f.flush_failed = true;
    return !f.flush_failed;
}

struct Link : Object {
    std::string target;
    Link() : Object(ObjType::SymLink) {}
};

uint64_t ToFileTime(fs::file_time_type t) {
    using namespace std::chrono;
    auto sys = time_point_cast<nanoseconds>(clock_cast<system_clock>(t));
    return uint64_t(sys.time_since_epoch().count() / 100 + 116444736000000000ll);
}

void FillNetworkInfo(uint32_t out, uint64_t t, uint64_t size, bool dir) {
    for (int i = 0; i < 4; i++) W64(out + i * 8, t);
    W64(out + 0x20, (size + 0xFFF) & ~0xFFFull);
    W64(out + 0x28, size);
    W32(out + 0x30, dir ? 0x10 : 0x80);  // FILE_ATTRIBUTE_DIRECTORY or NORMAL
}

void FillNetworkInfo(uint32_t out, const fs::path& p) {
    std::error_code ec;
    bool dir = fs::is_directory(p, ec);
    FillNetworkInfo(out, ToFileTime(fs::last_write_time(p, ec)), dir ? 0 : fs::file_size(p, ec), dir);
}

void FillNetworkInfo(uint32_t out, const Disc::Entry& e) {
    FillNetworkInfo(out, MountedDisc()->Time(), e.dir ? 0 : e.size, e.dir);
}

#ifdef _WIN32
void FillHostFileTimes(uint32_t out, const FILE_BASIC_INFO& info) {
    W64(out, uint64_t(info.CreationTime.QuadPart));
    W64(out + 8, uint64_t(info.LastAccessTime.QuadPart));
    W64(out + 16, uint64_t(info.LastWriteTime.QuadPart));
    W64(out + 24, uint64_t(info.ChangeTime.QuadPart));
}

void FillNetworkInfo(uint32_t out, const FILE_BASIC_INFO& basic, const FILE_STANDARD_INFO& standard) {
    FillHostFileTimes(out, basic);
    W64(out + 32, uint64_t(standard.AllocationSize.QuadPart));
    W64(out + 40, uint64_t(standard.EndOfFile.QuadPart));
    W32(out + 48, basic.FileAttributes);
}
#endif

bool WildMatch(std::string_view pat, std::string_view s) {
    size_t p = 0, i = 0, star = std::string_view::npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == '?' || std::toupper(uint8_t(pat[p])) == std::toupper(uint8_t(s[i])))) {
            p++;
            i++;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = i;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            i = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') p++;
    return p == pat.size();
}

// past 2 GB a long offset wraps on Windows
bool Seek(FILE* fp, uint64_t pos) {
#ifdef _WIN32
    return _fseeki64(fp, int64_t(pos), SEEK_SET) == 0;
#else
    return fseeko(fp, off_t(pos), SEEK_SET) == 0;
#endif
}

void IoStatus(uint32_t iosb, uint32_t status, uint32_t info) {
    if (!iosb) return;
    W32(iosb, status);
    W32(iosb + 4, info);
}

std::shared_ptr<File> FileFromHandle(uint32_t h) {
    ObjectRef o = FromHandle(h);
    if (!o || o->type != ObjType::File) return nullptr;
    return std::static_pointer_cast<File>(std::move(o));
}

std::string RootedName(std::string_view name, uint32_t root_handle) {
    if (!root_handle) return {};
    const auto root = FileFromHandle(root_handle);
    if (!root) return {};

    std::string full;
    full.reserve(root->xbox.size() + 1 + name.size());
    full.append(root->xbox);
    full.push_back('\\');
    full.append(name);
    return NormalizeMountPath(std::move(full));
}

std::string ObjectName(uint32_t attrs) {
    return ReadAnsiString(R32(attrs + 4));
}

std::string OpenObjectName(uint32_t attrs) {
    auto name = ObjectName(attrs);
    // The handle must retain the same rooted name used for this lookup.
    // A later relative open cannot depend on the parent handle staying open.
    auto full = RootedName(name, R32(attrs));
    if (!full.empty()) return full;
    return name;
}

void Complete(uint32_t event, uint32_t apc, uint32_t apc_ctx, uint32_t iosb) {
    if (event)
        if (ObjectRef e = FromHandle(event)) SetEvent(*e);
    if (apc && Current()) QueueApc(*Current(), apc, apc_ctx, iosb, 0);
}

}  // namespace

std::string ReadAnsiString(uint32_t str) {
    if (!str) return {};
    uint16_t len = R16(str);
    uint32_t buf = R32(str + 4);
    if (!buf) return {};
    return std::string(reinterpret_cast<const char*>(HostPtr(buf)), len);
}

std::string ReadCString(uint32_t va, size_t max) {
    std::string s;
    if (!va) return s;
    for (size_t i = 0; i < max; i++) {
        char c = char(G<uint8_t>(va + uint32_t(i)));
        if (!c) break;
        s += c;
    }
    return s;
}

void MountDefaults(const std::string& game_dir, const std::string& data_dir, std::string_view image_path) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    fs::path d = data_dir;
    g_hdd_root = fs::absolute(d).lexically_normal();
    g_devices[kCdRom] = game_dir;
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION1"] = d / "E";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION2"] = d / "C";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION3"] = d / "X";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION4"] = d / "Y";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION5"] = d / "Z";
    for (auto& [k, v] : g_devices) {
        std::error_code ec;
        fs::create_directories(v, ec);
    }
    // A title started from a disc folder (a demo launcher, for one) finds its files under D: there.
    const std::string folder = temp_recomp::DiscImageFolder(image_path);
    g_links["\\??\\D:"] = "\\Device\\CdRom0" + folder;
    const Disc* disc = MountedDisc();
    LOGI("files: D: is %s%s, hard disk under %s", disc ? disc->Path().string().c_str() : game_dir.c_str(),
         folder.c_str(), data_dir.c_str());
}

#include "utility_mount.inc"

bool CreateSymbolicLink(const std::string& link, const std::string& target) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    g_links[Upper(NormalizeMountPath(link))] = NormalizeMountPath(target);
    LOGI("files: link %s -> %s", link.c_str(), target.c_str());
    return true;
}

bool DeleteSymbolicLink(const std::string& link) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    return g_links.erase(Upper(NormalizeMountPath(link))) != 0;
}

std::string QuerySymbolicLink(const std::string& link) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    auto it = g_links.find(Upper(NormalizeMountPath(link)));
    return it == g_links.end() ? std::string() : it->second;
}

namespace {

using HostStream = std::unique_ptr<FILE, decltype(&std::fclose)>;

struct ProtectedHostOpen {
    HostStream stream{nullptr, std::fclose};
    std::string path;

    ExactHostFileProbe ForOpen(bool regular_read, uint32_t access, uint32_t sharing, uint32_t options) noexcept {
#if defined(_WIN32) && !defined(TEMP_RECOMP_CHUNK_STORAGE)
        if (regular_read && IsProtectedHostRead(access, sharing, options))
            return {TryExact, this};
#else
        (void)regular_read;
        (void)access;
        (void)sharing;
        (void)options;
#endif
        return {};
    }

#if defined(_WIN32) && !defined(TEMP_RECOMP_CHUNK_STORAGE)
private:
    static bool IsOrdinaryFilePath(std::wstring_view path) noexcept {
        if (path.size() < 4 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/') ||
            path.find(L':', 2) != path.npos)
            return false;
        const auto name = path.substr(path.find_last_of(L"\\/") + 1);
        auto stem = name.substr(0, name.find(L'.'));
        while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
        if (stem.empty()) return false;
        if (stem.size() > 7) return true;

        const auto same = [stem](std::wstring_view device) {
            return std::equal(stem.begin(), stem.end(), device.begin(), device.end(), [](wchar_t a, wchar_t b) {
                return (a >= L'a' && a <= L'z' ? a - L'a' + L'A' : a) == b;
            });
        };
        if (same(L"CON") || same(L"PRN") || same(L"AUX") || same(L"NUL") ||
            same(L"CONIN$") || same(L"CONOUT$")) return false;
        if (stem.size() == 4) {
            const wchar_t digit = stem.back();
            if ((digit >= L'1' && digit <= L'9') || digit == 0xb9 || digit == 0xb2 || digit == 0xb3) {
                const auto prefix = stem.substr(0, 3);
                if (CompareStringOrdinal(prefix.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
                    CompareStringOrdinal(prefix.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL)
                    return false;
            }
        }
        return true;
    }

    static ExactHostFileProbe::Result TryExact(const fs::path& exact, void* request) {
        using Result = ExactHostFileProbe::Result;
        auto& opened = *static_cast<ProtectedHostOpen*>(request);
        if (!IsOrdinaryFilePath(exact.native())) return Result::Unknown;
        std::string narrow;
        try {
            narrow = exact.string();
            // Reuse a handle only for the exact path the normal CRT open would get.
            if (fs::path(narrow).native() != exact.native()) return Result::Unknown;
        } catch (const std::system_error&) {
            return Result::Unknown;
        }

        // A CRT-side failure may leave the last native error untouched.
        if (_set_doserrno(0) != 0) return Result::Unknown;
        HostStream stream(_fsopen(narrow.c_str(), "rb", _SH_DENYWR), std::fclose);
        if (!stream) {
            unsigned long status = 0;
            if (_get_doserrno(&status) == 0 &&
                (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND))
                return Result::Missing;
            return Result::Unknown;
        }
        const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream.get())));
        FILE_STANDARD_INFO info{};
        if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK ||
            !GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info)) ||
            info.Directory || info.DeletePending)
            return Result::Unknown;
        opened.path = std::move(narrow);
        opened.stream = std::move(stream);
        return Result::Regular;
    }
#endif
};

struct Target {
    std::string host;                    // empty on the disc image or unmapped
    bool disc = false;                   // on the mounted disc image
    bool canonical_request = false;      // original name needs no normalization
    const Disc::Entry* entry = nullptr;  // there: the file or folder, null when missing
};

Target Resolve(const std::string& xbox_path, uint32_t root_handle, fs::file_status* regular_file = nullptr,
               ExactHostFileProbe probe = {}, ProtectedHostOpen* opened = nullptr) {
    // Keep the guest spelling borrowed until normalization or an alias changes it.
    std::string rewritten = RootedName(xbox_path, root_handle);
    std::string_view p = rewritten.empty() ? xbox_path : rewritten;
    const bool borrowed = p.data() != rewritten.data();
    const bool canonical_request = borrowed &&
        p.find('/') == std::string_view::npos && p.find("\\\\") == std::string_view::npos &&
        (p.size() <= 1 || p.back() != '\\');
    if (borrowed && !canonical_request) {
        rewritten = NormalizeMountPath(xbox_path);
        p = rewritten;
    }
    if (p.size() >= 2 && p[1] == ':') {
        if (p.data() == rewritten.data()) {
            rewritten.insert(0, "\\??\\");
        } else {
            rewritten.reserve(4 + p.size());
            rewritten.assign("\\??\\");
            rewritten.append(p);
        }
        p = rewritten;
    }
    std::unique_lock lock(g_links_lock);
    temp_recomp::storage::ExpandMountAliases(p, rewritten, g_links);
    const std::pair<const std::string, fs::path>* best = nullptr;
    for (auto& e : g_devices)
        if (MatchesFoldedMountPrefix(p, e.first))
            if (!best || e.first.size() > best->first.size()) best = &e;
    if (!best) return {};
    const bool utility = best->first == "\\DEVICE\\HARDDISK0\\PARTITION5";
    if (utility && UtilityCacheBypassed()) {
        LOG_FIRST(1, "native utility disk cache: bypassed by explicit host policy");
        return {};
    }
    const auto rest = std::string_view(p).substr(best->first.size());
    // A colon in a component would let fs::path treat it as a host drive.
    if (rest.find(':') != std::string_view::npos) return {};
    const Disc* disc = best->first == kCdRom ? MountedDisc() : nullptr;
    if (disc && !DeveloperMovie().Enabled()) return {{}, true, canonical_request, disc->Find(rest)};

    if (disc) {
        std::vector<std::string> parts;
        auto remaining = rest;
        for (auto part = temp_recomp::storage::TakeHostPathComponent(remaining); !part.empty();
             part = temp_recomp::storage::TakeHostPathComponent(remaining))
            parts.emplace_back(part);
        // The link lock also serializes opt-in movie selection.
        DeveloperMovie().Remap(parts);
        return {{}, true, canonical_request, disc->Find(parts)};
    }
    // Own the selected root for this request before the mount table can change.
    // Utility lookups still serialize with the existing cache cleanup.
    fs::path root = best->second;
    if (!utility) lock.unlock();
    const auto path = MatchCase(std::move(root), rest, regular_file, probe);
    if (opened && opened->stream) return {std::move(opened->path)};
    auto host = path.string();
    // OpenHostStream receives the narrow path. Reuse status only if it names the same path.
    if (regular_file && fs::is_regular_file(*regular_file) && fs::path(host).native() != path.native())
        *regular_file = {};
    return {std::move(host)};
}

// the disc image is read only: nothing on it is created, replaced or written
uint32_t OpenOnDisc(const Target& target, std::string&& name, uint32_t handle_out, uint32_t iosb, uint32_t disposition,
                    uint32_t options) {
    const auto* e = target.entry;
    if (!e && (disposition == 1 || disposition == 4)) {  // FILE_OPEN or FILE_OVERWRITE need an existing file
        LOG_FIRST(200, "missing %s", name.c_str());
        IoStatus(iosb, kObjectNameNotFound, 5);
        return kObjectNameNotFound;
    }
    // A successful FILE_DELETE_ON_CLOSE open must be able to remove its entry.
    if (!e || (disposition != 1 && disposition != 3) || (options & 0x1000)) {
        IoStatus(iosb, kAccessDenied, 0);
        return kAccessDenied;
    }
    if (!e->dir && (options & 1)) {  // FILE_DIRECTORY_FILE
        IoStatus(iosb, kNotADirectory, 0);
        return kNotADirectory;
    }
    if (e->dir && !(options & 1) && (options & 0x40)) {  // options 1 FILE_DIRECTORY_FILE, 0x40 FILE_NON_DIRECTORY_FILE
        IoStatus(iosb, kFileIsADirectory, 0);
        return kFileIsADirectory;
    }
    auto f = MakeFileObject(e->dir);
    if (target.canonical_request)
        f->xbox = std::move(name);
    else
        f->xbox = NormalizeMountPath(name);
    f->entry = e;
    SetIoMode(*f, options);
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, 1);
    LOG_FIRST(400, "open %s", (target.canonical_request ? f->xbox : name).c_str());
    return kSuccess;
}

#ifdef TEMP_RECOMP_CHUNK_STORAGE
// Resolve read-only logical files/directories before consulting the host tree.
// Their headers and sidecar directory times supply metadata even when no raw
// payload or physical source subdirectory exists.
std::optional<uint32_t> OpenOnPacked(const fs::path& host,const std::string& name,
                                    uint32_t handle_out,uint32_t iosb,uint32_t disposition,uint32_t options) {
    try {
        const auto* info=ChunkInfo(host);if(!info)return {};
        if((disposition!=1&&disposition!=3)||(options&0x1000)){IoStatus(iosb,kAccessDenied,0);return kAccessDenied;}
        if((options&1)&&!info->directory){IoStatus(iosb,0xC0000103,0);return 0xC0000103;} // STATUS_NOT_A_DIRECTORY
        if((options&0x40)&&info->directory){IoStatus(iosb,kFileIsADirectory,0);return kFileIsADirectory;}
        auto f=MakeFileObject(info->directory);f->host=host;f->xbox=NormalizeMountPath(name);SetIoMode(*f,options);
        f->packed_info=*info;f->packed_checked=true;
        if(!f->dir){f->packed=OpenChunked(host);if(!f->packed)throw std::runtime_error("Packed file missing from inventory");}
        W32(handle_out,NewHandle(f));IoStatus(iosb,kSuccess,1);return kSuccess;
    }catch(const std::exception& error){LOGW("packed filesystem open failed: %s",error.what());IoStatus(iosb,kUnsuccessful,0);return kUnsuccessful;}
}
#endif

}  // namespace


void ReportChunkStorage() {
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    const char* enabled=std::getenv("TEMP_RECOMP_CHUNK_DIAGNOSTICS");
    if(!enabled||std::strcmp(enabled,"1"))return;
    auto& state=RuntimeChunks();auto s=state.mount?state.mount->Stats():temp_recomp::storage::ChunkStats{};
    LOGR("native chunk stats: enabled %u files %zu reads %llu hits %llu decoded %llu encoded_bytes %llu decoded_bytes %llu requested_bytes %llu read_ns %llu max_read_ns %llu over1ms %llu over4ms %llu over16ms %llu errors %llu cache_bytes %zu scratch_bytes %zu decoder_bytes %zu",
        unsigned(bool(state.mount)),state.mount?state.mount->Files():0,
        (unsigned long long)s.reads,(unsigned long long)s.hits,(unsigned long long)s.decoded,
        (unsigned long long)s.compressed_bytes,(unsigned long long)s.decoded_bytes,(unsigned long long)s.requested_bytes,
        (unsigned long long)s.read_ns,(unsigned long long)s.max_read_ns,(unsigned long long)s.over_1ms,
        (unsigned long long)s.over_4ms,(unsigned long long)s.over_16ms,(unsigned long long)s.errors,
        s.cached_bytes,s.scratch_bytes,s.decoder_bytes);
    LOGR("native chunk extras: allocations %llu index_reads %llu seeks %llu reserved_bytes %zu ahead_scheduled %llu ahead_decoded %llu ahead_ready %llu ahead_used %llu ahead_discarded %llu ahead_errors %llu ahead_cancelled %llu ahead_throttled %llu ahead_buffer_bytes %zu ahead_decoder_bytes %zu ahead_pending %zu",
        (unsigned long long)s.allocations,(unsigned long long)s.index_reads,(unsigned long long)s.seeks,s.cache_reserved_bytes,
        (unsigned long long)s.ahead_scheduled,(unsigned long long)s.ahead_decoded,(unsigned long long)s.ahead_ready,
        (unsigned long long)s.ahead_used,(unsigned long long)s.ahead_discarded,(unsigned long long)s.ahead_errors,(unsigned long long)s.ahead_cancelled,(unsigned long long)s.ahead_throttled,
        s.ahead_buffer_bytes,s.ahead_decoder_bytes,s.ahead_pending);
#endif
}

std::string ResolvePath(const std::string& xbox_path, uint32_t root_handle) { return Resolve(xbox_path, root_handle).host; }

bool ReadGameFile(const std::string& xbox_path, std::vector<uint8_t>& out) {
    Target t = Resolve(xbox_path, 0);
    if (t.disc) {
        if (!t.entry || t.entry->dir) return false;
        out.resize(t.entry->size);
        return MountedDisc()->Read(*t.entry, 0, out.data(), t.entry->size) == t.entry->size;
    }
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    try {
        if(auto packed=OpenChunked(t.host)) {
            TEMP_XBE_ZONE("Native compressed host file read");
            if(packed->Size()>out.max_size())return false;
            out.resize(size_t(packed->Size()));
            return packed->Read(0,out.data(),out.size())==out.size();
        }
    } catch(const std::exception& error) {LOGW("chunked host file read failed: %s",error.what());return false;}
#endif
    std::ifstream f(t.host, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

// exports

static uint32_t DirectoryCreationStatus(const std::error_code& error) {
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
        error == std::errc::read_only_file_system) return kAccessDenied;
    if (error == std::errc::not_a_directory) return kNotADirectory;
    if (error == std::errc::file_exists) return kObjectNameCollision;
    if (error == std::errc::no_such_file_or_directory) return kObjectPathNotFound;
    if (error == std::errc::invalid_argument || error == std::errc::filename_too_long) return kInvalidParameter;
    if (error == std::errc::no_space_on_device) return 0xC000007F; // disk full
    return kUnsuccessful;
}

static bool CanReuseOpenStatus(uint32_t access, uint32_t options) {
    // Generic read, synchronize, read control, and read data/EA/attributes.
    constexpr uint32_t kReadAccess = 0x80120089;
    constexpr uint32_t kDirectoryOrDeleteOnClose = 0x1 | 0x1000;
    return !(access & ~kReadAccess) && !(options & kDirectoryOrDeleteOnClose);
}

KERNEL_EXPORT(190, NtCreateFile, 9) {
#ifdef TEMP_RECOMP_TRACY
    ZoneNamedN(file_open, "Native file create-open", TraceAssetIo());
#endif
    uint32_t handle_out = a[0], access = a[1], attrs = a[2], iosb = a[3], disposition = a[7], options = a[8];
    std::string name = OpenObjectName(attrs);
    const bool reuse_status = disposition == 1 && CanReuseOpenStatus(access, options);
    fs::file_status path_status;
    ProtectedHostOpen opened;
    Target t = Resolve(name, 0, reuse_status ? &path_status : nullptr,
                       opened.ForOpen(reuse_status, access, a[6], options), &opened);
    if (t.disc) return OpenOnDisc(t, std::move(name), handle_out, iosb, disposition, options);
    const std::string& host = t.host;
    if (host.empty()) {
        LOGW("NtCreateFile: no mapping for %s", name.c_str());
        IoStatus(iosb, kObjectPathNotFound, 0);
        return kObjectPathNotFound;
    }
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if(auto status=OpenOnPacked(host,name,handle_out,iosb,disposition,options))return *status;
#endif
    std::error_code ec;
    if (!fs::is_regular_file(path_status)) path_status = fs::status(host, ec);
    const bool exists = fs::exists(path_status);
    const bool is_dir = fs::is_directory(path_status);
    bool want_dir = options & 1;
    uint32_t info = 1;  // FILE_OPENED
    if (want_dir || is_dir) {
        if (!exists) {
            if (disposition == 1 || disposition == 4) {
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            const bool created = fs::create_directories(host, ec);
            if (ec) {
                const uint32_t status = DirectoryCreationStatus(ec);
                IoStatus(iosb, status, 0);
                return status;
            }
            if (created) info = 2;
            else if (disposition == 2) {
                IoStatus(iosb, kObjectNameCollision, 4);
                return kObjectNameCollision;
            }
        } else if (disposition == 2) {
            IoStatus(iosb, kObjectNameCollision, 4);
            return kObjectNameCollision;
        }
        if (exists && !is_dir) {
            IoStatus(iosb, kNotADirectory, 0);
            return kNotADirectory;
        }
        if (!want_dir && (options & 0x40)) {
            IoStatus(iosb, kFileIsADirectory, 0);
            return kFileIsADirectory;
        }
        auto f = std::make_shared<DirectoryFile>();
        f->host = host;
        f->xbox = NormalizeMountPath(name);
        W32(handle_out, NewHandle(f));
        IoStatus(iosb, kSuccess, info);
        return kSuccess;
    }
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    std::unique_ptr<temp_recomp::storage::ChunkFile> packed;
    try {packed=OpenChunked(host);}catch(const std::exception& error){LOGW("chunked asset open failed: %s",error.what());IoStatus(iosb,kUnsuccessful,0);return kUnsuccessful;}
    if(packed&&((disposition!=1&&disposition!=3)||(options&0x1000))){IoStatus(iosb,kAccessDenied,0);return kAccessDenied;}
#endif
    const char* mode = nullptr;
    switch (disposition) {
        case 0:  // supersede
        case 5:  // overwrite if
            mode = "w+b";
            info = exists ? 3 : 2;
            break;
        case 1:  // open
            if (!exists) {
                LOG_FIRST(200, "missing %s", name.c_str());
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            mode = "r+b";
            break;
        case 2:  // create
            if (exists) {
                IoStatus(iosb, kObjectNameCollision, 4);
                return kObjectNameCollision;
            }
            mode = "w+b";
            info = 2;
            break;
        case 3:  // open if
            mode = exists ? "r+b" : "w+b";
            info = exists ? 1 : 2;
            break;
        case 4:  // overwrite
            if (!exists) {
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            mode = "w+b";
            info = 3;
            break;
        default:
            return kInvalidParameter;
    }
    // a file in a missing folder fails as on the console: XAPI probes saves with OPEN_ALWAYS
    if (!exists && !fs::is_directory(fs::path(host).parent_path(), ec)) {
        IoStatus(iosb, kObjectPathNotFound, 0);
        return kObjectPathNotFound;
    }
#ifdef _WIN32
    if(MetadataOnlyAccess(access)) {
        auto f=std::make_shared<File>();f->host=host;f->xbox=NormalizeMountPath(name);
        f->metadata_handle=OpenMetadataHandle(host,access,a[6],mode[0]=='w');
        if(f->metadata_handle==INVALID_HANDLE_VALUE){auto status=NativeFileError(GetLastError());IoStatus(iosb,status,0);return status;}
        f->delete_on_close=options&0x1000;
        W32(handle_out,NewHandle(f));IoStatus(iosb,kSuccess,info);return kSuccess;
    }
#endif
    bool protected_read = bool(opened.stream);
    if (!opened.stream)
        opened.stream.reset(OpenHostStream(host, mode, a[1], a[6], options, protected_read));
    if (!opened.stream) {
        LOGW("NtCreateFile: cannot open %s", host.c_str());
        IoStatus(iosb, kAccessDenied, 0);
        return kAccessDenied;
    }
    auto f = std::make_shared<File>();
    f->host = host;
    f->xbox = NormalizeMountPath(name);
    f->fp = opened.stream.release();
    f->protected_read = protected_read;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    f->packed=std::move(packed);f->packed_checked=true;
#endif
    f->delete_on_close = options & 0x1000;  // FILE_DELETE_ON_CLOSE
    SetIoMode(*f, options);
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, info);
    LOG_FIRST(400, "open %s", name.c_str());
    return kSuccess;
}

KERNEL_EXPORT(202, NtOpenFile, 6) {
#ifdef TEMP_RECOMP_TRACY
    ZoneNamedN(file_open, "Native file open", TraceAssetIo());
#endif
    // same as create with FILE_OPEN
    uint32_t handle_out = a[0], attrs = a[2], iosb = a[3], options = a[5];
    std::string name = OpenObjectName(attrs);
    fs::file_status path_status;
    const bool reuse_status = CanReuseOpenStatus(a[1], options);
    ProtectedHostOpen opened;
    Target t = Resolve(name, 0, reuse_status ? &path_status : nullptr,
                       opened.ForOpen(reuse_status, a[1], a[4], options), &opened);
    if (t.disc) return OpenOnDisc(t, std::move(name), handle_out, iosb, 1, options);
    const std::string& host = t.host;
    std::error_code ec;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if(!host.empty())if(auto status=OpenOnPacked(host,name,handle_out,iosb,1,options))return *status;
#endif
    if (!host.empty() && !fs::is_regular_file(path_status)) path_status = fs::status(host, ec);
    if (!fs::exists(path_status)) {
        LOG_FIRST(200, "missing %s", name.c_str());
        const uint32_t status = host.empty() ? kObjectPathNotFound : kObjectNameNotFound;
        IoStatus(iosb, status, 5);
        return status;
    }
    const bool is_dir = fs::is_directory(path_status);
    if ((options & 1) && !is_dir) {
        IoStatus(iosb, kNotADirectory, 0);
        return kNotADirectory;
    }
    if ((options & 0x40) && is_dir) {
        IoStatus(iosb, kFileIsADirectory, 0);
        return kFileIsADirectory;
    }
    auto f = MakeFileObject(is_dir);
    f->host = host;
    f->xbox = NormalizeMountPath(name);
    SetIoMode(*f, options);
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    try {f->packed=OpenChunked(host);f->packed_checked=true;}catch(const std::exception& error){LOGW("chunked asset open failed: %s",error.what());IoStatus(iosb,kUnsuccessful,0);return kUnsuccessful;}
    if(f->packed&&(options&0x1000)){IoStatus(iosb,kAccessDenied,0);return kAccessDenied;}
#endif
    if (!f->dir) {
#ifdef _WIN32
        if(MetadataOnlyAccess(a[1])) {
            f->metadata_handle=OpenMetadataHandle(host,a[1],a[4],false);
            if(f->metadata_handle==INVALID_HANDLE_VALUE){auto status=NativeFileError(GetLastError());IoStatus(iosb,status,0);return status;}
            W32(handle_out,NewHandle(f));IoStatus(iosb,kSuccess,1);return kSuccess;
        }
#endif
        if (opened.stream) {
            f->fp = opened.stream.release();
            f->protected_read = true;
        } else {
            f->fp = OpenHostStream(host, "r+b", a[1], a[4], options, f->protected_read);
        }
        if (!f->fp) {
            IoStatus(iosb, kAccessDenied, 0);
            return kAccessDenied;
        }
    }
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, 1);
    return kSuccess;
}

// I/O completes before the call returns: the status block is written, then the file object, the event and the
// APC are signalled (GetOverlappedResult without an event waits on the file handle). A request on an
// asynchronous handle that fails at once with an error status was never pending: as in the console's I/O
// manager its status block, file object, event and APC stay untouched (the event cleared, as the request
// clears it first). XAPI ReadFile has put STATUS_PENDING in the OVERLAPPED, so a later GetOverlappedResult
// returns TRUE. The Tao Feng demo reads ahead one block past the end of a file, sets the event itself when
// that read fails, and shows its disc error if GetOverlappedResult fails when it closes the file.
static uint32_t Finish(File& f, uint32_t status, uint32_t n, uint32_t event, uint32_t apc, uint32_t apc_ctx, uint32_t iosb) {
    if ((status >> 30) >= 2) LOGI("io %s: status %08X after %u bytes", f.xbox.c_str(), status, n);
    if (!f.synchronous && (status >> 30) == 3) {
        if (event)
            if (ObjectRef e = FromHandle(event)) ResetEvent(*e);
        return status;
    }
    IoStatus(iosb, status, n);
    SetEvent(f);
    Complete(event, apc, apc_ctx, iosb);
    return status;
}

static uint64_t Offset(File& f, uint32_t off) {
    int64_t o = off ? int64_t(R64(off)) : -1;
    return o >= 0 ? uint64_t(o) : f.pos;
}

// pages is the FILE_SEGMENT_ELEMENT array for scatter and gather, 0 for one buffer
static uint32_t Transfer(const Args& a, bool write, uint32_t pages) {
    uint32_t h = a[0], event = a[1], apc = a[2], apc_ctx = a[3], iosb = a[4], buf = a[5], len = a[6], off = a[7];
    auto f = FileFromHandle(h);
#ifdef _WIN32
    if(f&&f->metadata_handle!=INVALID_HANDLE_VALUE){IoStatus(iosb,kAccessDenied,0);return kAccessDenied;}
#endif
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if (!f || (!f->fp && !f->entry && !f->packed)) {LOGI("io handle %08X: not a file",h);return kInvalidHandle;}
#else
    if (!f || (!f->fp && !f->entry)) {LOGI("io handle %08X: not a file",h);return kInvalidHandle;}
#endif
    // Opt-in diagnostics only: keep ordinary I/O timing, completion and data
    // behavior unchanged. Requested bytes occupy the high32 value bits; low
    // bits identify source (1 disc,2 host,3 packed), write(bit8), scatter(bit9),
    // and host-enforced protected read(bit10).
#ifdef TEMP_RECOMP_TRACY
    const bool trace_io = TraceAssetIo();
    ZoneNamedN(asset_request, "Native file request", trace_io);
    if (asset_request.IsActive()) {
        ZoneTextV(asset_request, f->xbox.data(), std::min<size_t>(f->xbox.size(), 512));
    }
#endif
    if (write && (f->entry || f->protected_read)) return kAccessDenied;
    ResetEvent(*f);
    std::lock_guard<std::mutex> lock(f->io);
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    try {
        if(!f->packed_checked){f->packed=OpenChunked(f->host);f->packed_checked=true;}
        if(write&&f->packed)return Finish(*f,kAccessDenied,0,event,apc,apc_ctx,iosb);
    }catch(const std::exception& error){LOGW("chunked asset open failed: %s",error.what());return Finish(*f,kUnsuccessful,0,event,apc,apc_ctx,iosb);}
#endif
#ifdef TEMP_RECOMP_TRACY
    // Source metadata follows lazy codec selection under the existing I/O lock.
    if (asset_request.IsActive()) {
        uint32_t source = f->entry ? 1u : 2u;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
        if (f->packed) source = 3u;
#endif
        ZoneValueV(asset_request, (uint64_t(len) << 32) | source | (write ? 256u : 0u) | (pages ? 512u : 0u) | (f->protected_read ? 1024u : 0u));
    }
#endif
    uint64_t pos = Offset(*f, off);
    bool host_stream = f->fp != nullptr;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    host_stream = host_stream && !f->packed;
#endif
    if (host_stream) {
        // Only an immutable, host-protected stream may reuse its known cursor.
        // Mutable/shared streams still position before every request.
        const bool reuse = f->protected_read && f->read_cursor_valid && f->read_cursor == pos;
        f->read_cursor_valid = false;
        if (!reuse && !Seek(f->fp, pos))
            return Finish(*f, kUnsuccessful, 0, event, apc, apc_ctx, iosb);
    }
    uint32_t n = 0;
    {
#ifdef TEMP_RECOMP_TRACY
        // One storage span per request, including scatter reads; avoid a zone
        // per4KiB page adding measurement work to large loading requests.
        ZoneNamedN(asset_transfer, "Native file storage transfer", trace_io);
#endif
        while (n < len) {
            uint32_t at = pages ? R32(pages + n / 0x1000 * 8) + n % 0x1000 : buf + n;
            uint32_t chunk = pages ? std::min(len - n, 0x1000 - n % 0x1000) : len;
            auto* destination = HostPtr(at);
            size_t done;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
            if (f->packed) {
                TEMP_XBE_ZONE("Native compressed asset read");
                auto host_write = temp_recomp::AdmitHostWrite(destination, chunk);
                try {done=f->packed->Read(pos+n,destination,chunk);}
                catch(const std::exception& error){if(f->synchronous)f->pos=pos+n;LOGW("chunked asset read failed: %s",error.what());return Finish(*f,kUnsuccessful,n,event,apc,apc_ctx,iosb);}
            } else
#endif
            if (f->entry) {
                // Disc::Read protects its own destination through the copy or I/O completion.
                done = MountedDisc()->Read(*f->entry, pos + n, destination, chunk);
            } else if (write) {
                done = std::fwrite(destination, 1, chunk, f->fp);
            } else {
                auto host_write = temp_recomp::AdmitHostWrite(destination, chunk);
                done = temp_recomp::storage::ReadHostStream(f->fp, destination, chunk,
                    f->protected_read && !pages && len == 1);
            }
            n += uint32_t(done);
            if (done < chunk) break;
        }
    }
    if (f->synchronous) f->pos = pos + n;
    if (host_stream && f->protected_read && n == len &&
        !std::feof(f->fp) && !std::ferror(f->fp)) {
        f->read_cursor = pos + n;
        f->read_cursor_valid = true;
    }
    if(!write&&n<len&&TraceAssetIo()){static std::atomic<unsigned>short_reads{0};if(short_reads.fetch_add(1,std::memory_order_relaxed)<64)LOGR("asset short read: %s offset %llu requested %u got %u source_size %u",f->xbox.c_str(),static_cast<unsigned long long>(pos),len,n,f->entry?f->entry->size:0);}
    if (n < len) {
        if (write) return Finish(*f, 0xC000007F, n, event, apc, apc_ctx, iosb);  // disk full
        if (host_stream && !temp_recomp::storage::ShortHostReadReachedEof(f->fp))
            return Finish(*f, kUnsuccessful, n, event, apc, apc_ctx, iosb);
        if (f->entry && !f->entry->dir &&
            !temp_recomp::storage::ShortDiscReadReachedEnd(f->entry->size, pos, n))
            return Finish(*f, kUnsuccessful, n, event, apc, apc_ctx, iosb);
        if (!n) return Finish(*f, kEndOfFile, 0, event, apc, apc_ctx, iosb);
    }
    const uint32_t status = Finish(*f, kSuccess, n, event, apc, apc_ctx, iosb);
    // The drive has already finished it: the status block, event and APC are set before the caller sees
    // STATUS_PENDING, an order the console allows too. A title may treat a short synchronous read as an
    // error (Burnout 2 reads 0x20000 bytes of a smaller file and takes the length from the status block).
    return !write && f->entry && f->device_queued ? kPending : status;
}

KERNEL_EXPORT(219, NtReadFile, 8) { return Transfer(a, false, 0); }
KERNEL_EXPORT(236, NtWriteFile, 8) { return Transfer(a, true, 0); }
// the buffer argument is an array of one page per element
KERNEL_EXPORT(220, NtReadFileScatter, 8) { return Transfer(a, false, a[5]); }
KERNEL_EXPORT(237, NtWriteFileGather, 8) { return Transfer(a, true, a[5]); }

#ifdef _WIN32
// Call with the file object's I/O lock held.
static uint32_t QueryHostFileInformation(const File& file, HANDLE handle, uint32_t iosb,
                                         uint32_t out, uint32_t need, uint32_t cls) {
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (!temp_recomp::QueryOpenFileInformation(handle, cls, basic, standard)) {
        const auto status = NativeFileError(GetLastError());
        IoStatus(iosb, status, 0);
        return status;
    }
    std::memset(HostPtr(out), 0, need);
    if (cls == 5) {
        W64(out, uint64_t(standard.AllocationSize.QuadPart));
        W64(out + 8, uint64_t(standard.EndOfFile.QuadPart));
        W32(out + 16, standard.NumberOfLinks);
        G<uint8_t>(out + 20) = standard.DeletePending || file.delete_on_close;
        G<uint8_t>(out + 21) = standard.Directory;
    } else if (cls == 4) {
        FillHostFileTimes(out, basic);
        W32(out + 32, basic.FileAttributes);
    } else {
        FillNetworkInfo(out, basic, standard);
    }
    IoStatus(iosb, kSuccess, need);
    return kSuccess;
}
#endif

KERNEL_EXPORT(211, NtQueryInformationFile, 5) {
#ifdef TEMP_RECOMP_TRACY
    ZoneNamedN(file_metadata, "Native file metadata query", TraceAssetIo());
    if (file_metadata.IsActive()) ZoneValueV(file_metadata, a[4]);
#endif
    const uint32_t iosb = a[1], out = a[2], len = a[3], cls = a[4];
    const auto finish = [&](uint32_t status, uint32_t count = 0) {
        IoStatus(iosb, status, count);
        return status;
    };
    const auto f = FileFromHandle(a[0]);
    if (!f) return finish(kInvalidHandle);
    const uint32_t need = temp_recomp::FileQueryInformationBytes(cls);
    if (!need) {
        LOG_FIRST(8, "NtQueryInformationFile: class %u", cls);
        return finish(kInvalidParameter);
    }
    if (len < need) return finish(kBufferTooSmall);
    if (!out) return finish(kInvalidParameter);
    // Position and mode are logical handle state, not disk metadata.
    if (cls == 14) {
        std::lock_guard<std::mutex> lock(f->io);
        W64(out, f->pos);
        return finish(kSuccess, need);
    }
    if (cls == 16 || cls == 22) {
        W32(out, 0);
        return finish(kSuccess, need);
    }
    if (cls == 6) {
        W64(out, temp_recomp::FileIndexNumber(f->xbox));
        return finish(kSuccess, need);
    }
#ifdef _WIN32
    if (f->metadata_handle != INVALID_HANDLE_VALUE) {
        std::lock_guard<std::mutex> lock(f->io);
        return QueryHostFileInformation(*f, f->metadata_handle, iosb, out, need, cls);
    }
    if (f->fp && (cls == 4 || cls == 5 || cls == 34)) {
        std::lock_guard<std::mutex> lock(f->io);
#ifdef TEMP_RECOMP_CHUNK_STORAGE
        if (!f->packed && !f->packed_info)
#endif
        {
            if (!f->protected_read && !FlushStream(*f)) return finish(kUnsuccessful);
            return QueryHostFileInformation(*f, temp_recomp::storage::HostFileHandle(f->fp), iosb, out, need, cls);
        }
    }
#endif
    // Publish buffered writes before size/time queries. Protected read-only
    // streams cannot have pending writes and metadata does not touch their cursor.
    if (f->fp && !f->protected_read) {
        std::lock_guard<std::mutex> lock(f->io);
        if (!FlushStream(*f)) return finish(kUnsuccessful);
    }
    std::error_code ec;
    switch (cls) {
        case 4: {  // FileBasicInformation
            uint64_t t = f->entry ? MountedDisc()->Time() :
#ifdef TEMP_RECOMP_CHUNK_STORAGE
                f->packed_info ? ToFileTime(f->packed_info->modified) :
#endif
                ToFileTime(fs::last_write_time(f->host, ec));
            for (int i = 0; i < 4; i++) W64(out + i * 8, t);
            W32(out + 0x20, f->dir ? 0x10 : 0x80);
            W32(out + 0x24, 0);
            break;
        }
        case 5: {  // FileStandardInformation: query size exactly once
            uint64_t size = f->dir ? 0 : f->entry ? f->entry->size :
#ifdef TEMP_RECOMP_CHUNK_STORAGE
                f->packed ? f->packed->Size() :
#endif
                fs::file_size(f->host, ec);
            W64(out, (size + 0xFFF) & ~0xFFFull);
            W64(out + 8, size);
            W32(out + 0x10, 1);  // NumberOfLinks
            W32(out + 0x14, 0);
            G<uint8_t>(out + 0x15) = f->dir;  // Directory, after DeletePending
            break;
        }
        case 34:  // FileNetworkOpenInformation
#ifdef TEMP_RECOMP_CHUNK_STORAGE
            if(f->packed_info)FillNetworkInfo(out,ToFileTime(f->packed_info->modified),f->dir?0:f->packed->Size(),f->dir);
            else
#endif
            if (f->entry) FillNetworkInfo(out, *f->entry);
            else FillNetworkInfo(out, f->host);
            W32(out + 0x34, 0);
            break;
        default:
            return finish(kInvalidParameter);
    }
    return finish(kSuccess, need);
}

static uint32_t SetOpenFileSize(File& file, uint32_t input, uint32_t length,
                                temp_recomp::storage::FileSizeKind kind) {
    if (!input || length < sizeof(uint64_t)) return kInvalidParameter;
    const uint64_t size = R64(input);
    if (size > INT64_MAX) return kInvalidParameter;

    std::lock_guard<std::mutex> lock(file.io);
    if (file.entry || file.protected_read) return kAccessDenied;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if (file.packed || file.packed_info) return kAccessDenied;
#endif
    if (file.dir) return kFileIsADirectory;
    if (!file.fp) return kAccessDenied;
    if (!FlushStream(file)) return kUnsuccessful;

    const auto error = temp_recomp::storage::ResizeOpenFile(file.fp, static_cast<int64_t>(size), kind);
    if (!error) return kSuccess;
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
        error == std::errc::bad_file_descriptor) return kAccessDenied;
    if (error == std::errc::invalid_argument || error == std::errc::value_too_large)
        return kInvalidParameter;
    if (error == std::errc::operation_not_supported) return kNotSupported;
    if (error == std::errc::no_space_on_device) return 0xC000007F;  // disk full
    return kUnsuccessful;
}

KERNEL_EXPORT(226, NtSetInformationFile, 5) {
    uint32_t h = a[0], iosb = a[1], in = a[2], cls = a[4];
    auto f = FileFromHandle(h);
    if (cls == 19 || cls == 20) {  // FileAllocationInformation or FileEndOfFileInformation
        using temp_recomp::storage::FileSizeKind;
        const auto kind = cls == 19 ? FileSizeKind::Allocation : FileSizeKind::EndOfFile;
        const auto status = f ? SetOpenFileSize(*f, in, a[3], kind) : kInvalidHandle;
        IoStatus(iosb, status, 0);
        return status;
    }
    if (!f) return kInvalidHandle;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if ((f->entry||f->packed||f->packed_info) && cls != 14 && cls != 4) return kAccessDenied;
#else
    if (f->entry && cls != 14 && cls != 4) return kAccessDenied;
#endif
#ifdef _WIN32
    if(f->metadata_handle!=INVALID_HANDLE_VALUE&&(cls==4||cls==14)) {
        IoStatus(iosb,kAccessDenied,0);return kAccessDenied;
    }
#endif
    std::error_code ec;
    switch (cls) {
        case 14: {  // guest position; do not confuse it with the actual FILE cursor
            if (a[3] < sizeof(uint64_t)) {
                constexpr uint32_t info_length_mismatch = 0xC0000004;
                IoStatus(iosb, info_length_mismatch, 0);
                return info_length_mismatch;
            }
            const uint64_t position = in ? R64(in) : UINT64_MAX;
            if (position > INT64_MAX) {
                IoStatus(iosb, kInvalidParameter, 0);
                return kInvalidParameter;
            }
            std::lock_guard<std::mutex> lock(f->io);
            f->pos = position;
            break;
        }
        case 13:  // disposition
            f->delete_on_close = G<uint8_t>(in) != 0;
            break;
        case 10: {  // rename: ReplaceIfExists, RootDirectory, FileName (ANSI_STRING inline)
            if(a[3]<16){IoStatus(iosb,kInvalidParameter,0);return kInvalidParameter;}
            uint32_t root = R32(in + 4);
            std::string target = ReadAnsiString(in + 8);
            std::string host = ResolvePath(target, root);
            if (host.empty()) return kObjectPathNotFound;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
            try{if(ChunkInfo(host))return kAccessDenied;}catch(...){return kUnsuccessful;}
#endif
            std::lock_guard<std::mutex> lock(f->io);
#ifdef _WIN32
            if(f->metadata_handle!=INVALID_HANDLE_VALUE) {
                const auto wide=fs::path(host).make_preferred().wstring();
                const size_t bytes=offsetof(FILE_RENAME_INFO,FileName)+(wide.size()+1)*sizeof(wchar_t);
                std::vector<uint8_t> storage(bytes,0);
                auto* record=reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
                record->ReplaceIfExists=G<uint8_t>(in)!=0;record->RootDirectory=nullptr;
                record->FileNameLength=DWORD(wide.size()*sizeof(wchar_t));
                std::memcpy(record->FileName,wide.data(),record->FileNameLength);
                if(!SetFileInformationByHandle(f->metadata_handle,FileRenameInfo,record,DWORD(bytes))){
                    auto status=NativeFileError(GetLastError());IoStatus(iosb,status,0);return status;
                }
                f->host=host;break;
            }
#endif
            if (!FlushStream(*f)) {
                IoStatus(iosb, kUnsuccessful, 0);
                return kUnsuccessful;
            }
            fs::rename(f->host, host, ec);
            if (ec) {
                LOG_FIRST(8,"host rename failed: %s -> %s code %d %s",f->host.string().c_str(),host.c_str(),ec.value(),ec.message().c_str());
                return kAccessDenied;
            }
            f->host = host;
            break;
        }
        case 4: {  // basic: preserve the original copy's timestamps/attributes
#ifdef _WIN32
            if(a[3]<0x28){IoStatus(iosb,kInvalidParameter,0);return kInvalidParameter;}
            if(!f->fp){IoStatus(iosb,kAccessDenied,0);return kAccessDenied;}
            std::lock_guard<std::mutex> lock(f->io);
            if (!FlushStream(*f)) {
                IoStatus(iosb, kUnsuccessful, 0);
                return kUnsuccessful;
            }
            FILE_BASIC_INFO info{};
            info.CreationTime.QuadPart=int64_t(R64(in));info.LastAccessTime.QuadPart=int64_t(R64(in+8));
            info.LastWriteTime.QuadPart=int64_t(R64(in+16));info.ChangeTime.QuadPart=int64_t(R64(in+24));
            info.FileAttributes=R32(in+32);
            auto handle=reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(f->fp)));
            if(!SetFileInformationByHandle(handle,FileBasicInfo,&info,sizeof(info))){
                auto status=NativeFileError(GetLastError());IoStatus(iosb,status,0);return status;
            }
            break;
#else
            return kNotSupported;
#endif
        }
        default:
            LOG_FIRST(8, "NtSetInformationFile: class %u", cls);
            return kInvalidParameter;
    }
    IoStatus(iosb, kSuccess, 0);
    return kSuccess;
}

bool FilePhysicalSortKey(uint32_t handle, uint32_t& key) {
    const auto file = FileFromHandle(handle);
    if (!file) return false;
    key = file->entry ? uint32_t(file->entry->offset >> 11) : 0;
    return true;
}

KERNEL_EXPORT(218, NtQueryVolumeInformationFile, 5) {
    const uint32_t iosb = a[1], out = a[2], len = a[3], cls = a[4];
    const auto file = FileFromHandle(a[0]);
    auto finish = [&](uint32_t status, uint32_t count = 0) {
        IoStatus(iosb, status, count);
        return status;
    };
    if (!file) return finish(kInvalidHandle);

    uint32_t size;
    switch (cls) {
        case 1: size = 0x18; break; // FileFsVolumeInformation
        case 3: size = 0x18; break; // FileFsSizeInformation
        case 5: size = 0x10; break; // FileFsAttributeInformation
        case 7: size = 0x20; break; // FileFsFullSizeInformation
        default:
            LOG_FIRST(8, "NtQueryVolumeInformationFile: class %u", cls);
            return finish(kInvalidParameter);
    }
    if (len < size) return finish(kBufferTooSmall);
    if (!out) return finish(kInvalidParameter);

    if (cls == 3 || cls == 7) {
        using namespace temp_recomp::storage;
        VolumeSpace space{};
        std::error_code error;
        {
            const std::lock_guard lock(file->io);
            if (file->entry) {
                const auto* disc = MountedDisc();
                if (!disc) return finish(kInvalidHandle);
                space = ImageVolumeSpace(disc->ImageSize(error));
            } else {
                const fs::path* path = &file->host;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
                if (file->packed || file->packed_info) path = &RuntimeChunks().mount->SourceRoot();
#endif
                space = HostVolumeSpace(*path, error);
            }
        }
        if (error) return finish(error == std::errc::permission_denied ? kAccessDenied : kUnsuccessful);

        W64(out, space.capacity_units);
        W64(out + 8, space.caller_available_units);
        if (cls == 7) W64(out + 0x10, space.free_units);
        W32(out + size - 8, VolumeSpace::sectors_per_unit);
        W32(out + size - 4, VolumeSpace::bytes_per_sector);
    } else if (cls == 1) {
        std::memset(HostPtr(out), 0, size);
        W32(out + 8, 0x12345678);  // virtual volume serial number
    } else {
        W32(out, 0);
        W32(out + 4, 42);
        W32(out + 8, 4);
        std::memcpy(HostPtr(out + 12), "FATX", 4);
    }
    return finish(kSuccess, size);
}

KERNEL_EXPORT(207, NtQueryDirectoryFile, 10) {
    uint32_t h = a[0], event = a[1], apc = a[2], apc_ctx = a[3], iosb = a[4], out = a[5], len = a[6], cls = a[7],
             mask = a[8], restart = a[9];
    auto f = FileFromHandle(h);
    auto finish = [&](uint32_t status, uint32_t count = 0) {
        IoStatus(iosb, status, count);
        return status;
    };
    if (!f || !f->dir) return finish(kInvalidHandle);
    if (cls != 1) {
        LOG_FIRST(8, "NtQueryDirectoryFile: class %u", cls);
        return finish(kInvalidParameter);
    }
    const std::lock_guard lock(f->io);
    auto& listing = static_cast<DirectoryFile&>(*f);
    const bool refresh = !listing.listed || (restart & 0xFF);
    if (refresh) {
        // XAPI can pass a nonnull, empty OBJECT_STRING for *.*.
        std::string pattern = mask ? ReadAnsiString(mask) : "*";
        if (pattern.empty()) pattern = "*";
        listing.listed = false;
#ifdef TEMP_RECOMP_CHUNK_STORAGE
        if (f->packed_info) {
            listing.packed_entries.clear();
            try {
                for (auto& info : RuntimeChunks().mount->List(f->host)) {
                    if (WildMatch(pattern, info.name)) listing.packed_entries.push_back(std::move(info));
                }
            } catch (const std::exception& error) {
                LOGW("packed directory listing failed: %s", error.what());
                return finish(kUnsuccessful);
            }
        } else
#endif
        if (f->entry) {
            listing.disc_filtered = pattern != "*";
            listing.disc_entries.clear();
            if (listing.disc_filtered) {
                for (const auto& entry : f->entry->Children())
                    if (WildMatch(pattern, entry.name)) listing.disc_entries.push_back(&entry);
            }
        } else {
            const auto error = temp_recomp::storage::ReadHostDirectoryEntries(
                f->host, listing.entries, [&](const fs::directory_entry& entry) {
                    return WildMatch(pattern, entry.path().filename().string());
                });
            if (error == std::errc::no_such_file_or_directory) return finish(kObjectPathNotFound);
            if (error == std::errc::permission_denied) return finish(kAccessDenied);
            if (error == std::errc::not_a_directory) return finish(kNotADirectory);
            if (error) return finish(kUnsuccessful);
        }
        listing.next = 0;
        listing.listed = true;
        LOG_FIRST(80, "directory %s mask %s restart %u", f->xbox.c_str(),
                  pattern.c_str(), restart & 0xff);
    }
    const Disc::Entry* disc_entry = nullptr;
    std::string host_name;
    std::string_view fname;
    if (f->entry) {
        if (listing.disc_filtered) {
            if (listing.next >= listing.disc_entries.size()) return finish(refresh ? kNoSuchFile : kNoMoreFiles);
            disc_entry = listing.disc_entries[listing.next];
        } else {
            // The mounted catalog is immutable. A wildcard listing can read
            // it in order without building a second list of pointers.
            static const std::string wildcard = "*";
            const auto children = f->entry->Children();
            while (listing.next < children.size() && !WildMatch(wildcard, children[listing.next].name))
                ++listing.next;
            if (listing.next == children.size()) return finish(refresh ? kNoSuchFile : kNoMoreFiles);
            disc_entry = &children[listing.next];
        }
        fname = disc_entry->name;
    }
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    else if (f->packed_info) {
        if (listing.next >= listing.packed_entries.size()) return finish(refresh ? kNoSuchFile : kNoMoreFiles);
        fname = listing.packed_entries[listing.next].name;
    }
#endif
    else {
        if (listing.next >= listing.entries.size()) return finish(refresh ? kNoSuchFile : kNoMoreFiles);
        host_name = listing.entries[listing.next].path().filename().string();
        fname = host_name;
    }
    const size_t i = listing.next;
    uint32_t need = 0x40 + uint32_t(fname.size());
    if (len < need) return finish(kBufferTooSmall);
    if (!out) return finish(kInvalidParameter);
    std::memset(HostPtr(out), 0, need);
    // times, sizes and attributes sit at the same place
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if(f->packed_info){const auto& info=listing.packed_entries[i];FillNetworkInfo(out+8,ToFileTime(info.modified),info.directory?0:info.size,info.directory);}
    else
#endif
    if (disc_entry) FillNetworkInfo(out + 8, *disc_entry);
    else FillNetworkInfo(out + 8, listing.entries[i].path());
    // FILE_DIRECTORY_INFORMATION has EndOfFile before AllocationSize, the reverse of the network info
    W32(out + 0x38, R32(out + 8 + 0x30));
    uint64_t alloc = R64(out + 8 + 0x20), eof = R64(out + 8 + 0x28);
    W64(out + 0x28, eof);
    W64(out + 0x30, alloc);
    W32(out + 0x3C, uint32_t(fname.size()));
    std::memcpy(HostPtr(out + 0x40), fname.data(), fname.size());
    ++listing.next;
    IoStatus(iosb, kSuccess, need);
    Complete(event, apc, apc_ctx, iosb);
    return kSuccess;
}

KERNEL_EXPORT(210, NtQueryFullAttributesFile, 2) {
    std::string name = ReadAnsiString(R32(a[0] + 4));
    Target t = Resolve(name, R32(a[0]));
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    if(!t.disc){try{if(const auto* info=ChunkInfo(t.host)){FillNetworkInfo(a[1],ToFileTime(info->modified),info->directory?0:info->size,info->directory);return kSuccess;}}
        catch(const std::exception& error){LOGW("packed attributes failed: %s",error.what());return kUnsuccessful;}}
#endif
    if (t.disc) {
        if (t.entry) {
            FillNetworkInfo(a[1], *t.entry);
            return kSuccess;
        }
    } else if (!t.host.empty()) {
#ifdef _WIN32
        FILE_BASIC_INFO basic{};
        FILE_STANDARD_INFO standard{};
        const DWORD error = temp_recomp::QueryPathFileInformation(fs::path(t.host).c_str(), basic, standard);
        if (error == ERROR_SUCCESS) {
            FillNetworkInfo(a[1], basic, standard);
            return kSuccess;
        }
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            return NativeFileError(error);
#else
        std::error_code ec;
        if (fs::exists(t.host, ec)) {
            FillNetworkInfo(a[1], t.host);
            return kSuccess;
        }
#endif
    }
    LOG_FIRST(200, "missing %s", name.c_str());
    return kObjectNameNotFound;
}

KERNEL_EXPORT(195, NtDeleteFile, 1) {
    std::string host = ResolvePath(ReadAnsiString(R32(a[0] + 4)), R32(a[0]));
#ifdef TEMP_RECOMP_CHUNK_STORAGE
    try {if(ChunkInfo(host))return kAccessDenied;}catch(...){return kUnsuccessful;}
#endif
    std::error_code ec;
    if (host.empty() || !fs::remove(host, ec)) return kObjectNameNotFound;
    return kSuccess;
}

KERNEL_EXPORT(198, NtFlushBuffersFile, 2) {
    const auto f = FileFromHandle(a[0]);
    if (!f) {
        IoStatus(a[1], kInvalidHandle, 0);
        return kInvalidHandle;
    }
    std::lock_guard<std::mutex> lock(f->io);
    const auto status = FlushStream(*f) ? kSuccess : kUnsuccessful;
    IoStatus(a[1], status, 0);
    return status;
}

KERNEL_EXPORT(200, NtFsControlFile, 10) {
    IoStatus(a[4], kSuccess, 0);
    return kSuccess;
}

KERNEL_EXPORT(196, NtDeviceIoControlFile, 10) {
    uint32_t iosb = a[4], code = a[5], out = a[8], out_len = a[9];
    LOG_FIRST(16, "NtDeviceIoControlFile: code %08X", code);
    if (out && out_len) std::memset(HostPtr(out), 0, out_len);
    if (code == 0x70000 && out_len >= 0x18) {  // IOCTL_DISK_GET_DRIVE_GEOMETRY
        W64(out, 1000);
        W32(out + 8, 12);
        W32(out + 12, 255);
        W32(out + 16, 63);
        W32(out + 20, 512);
    }
    IoStatus(iosb, kSuccess, out_len);
    return kSuccess;
}

KERNEL_EXPORT(67, IoCreateSymbolicLink, 2) {
    CreateSymbolicLink(ReadAnsiString(a[0]), ReadAnsiString(a[1]));
    return kSuccess;
}

KERNEL_EXPORT(69, IoDeleteSymbolicLink, 1) {
    return DeleteSymbolicLink(ReadAnsiString(a[0])) ? kSuccess : kObjectNameNotFound;
}

KERNEL_EXPORT(203, NtOpenSymbolicLinkObject, 2) {
    std::string name = ObjectName(a[1]);
    std::string target = QuerySymbolicLink(name);
    if (target.empty()) return kObjectNameNotFound;
    auto l = std::make_shared<Link>();
    l->target = target;
    W32(a[0], NewHandle(l));
    return kSuccess;
}

KERNEL_EXPORT(215, NtQuerySymbolicLinkObject, 3) {
    ObjectRef o = FromHandle(a[0]);
    if (!o || o->type != ObjType::SymLink) return kInvalidHandle;
    auto& t = static_cast<Link&>(*o).target;
    uint32_t str = a[1];
    uint16_t maxlen = R16(str + 2);
    if (a[2]) W32(a[2], uint32_t(t.size()));
    if (t.size() > maxlen) return kBufferTooSmall;
    std::memcpy(HostPtr(R32(str + 4)), t.data(), t.size());
    W16(str, uint16_t(t.size()));
    return kSuccess;
}

}  // namespace kernel
