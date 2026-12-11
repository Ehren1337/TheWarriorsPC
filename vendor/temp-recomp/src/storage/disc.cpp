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
#include "disc.h"
#include "../runtime/core/host_memory_writes.h"
#include "disc_path_index.h"
#include "positioned_read_file.h"
#include "read_only_block.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <utility>
#ifndef _WIN32
#include <cerrno>
#include <sys/stat.h>
#endif

namespace kernel {

namespace {

constexpr uint32_t kSector = 2048;
// the game partition: at the start of an xiso, past the video partition of a whole original Xbox disc dump
constexpr uint64_t kPartitions[] = {0, 0x18300000};
// volume descriptor, sector 32 of the partition: magic, root table sector and size, FILETIME, magic again at +0x7EC
constexpr uint32_t kVolume = 32 * kSector;
constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";
constexpr size_t kMagicSize = sizeof(kMagic) - 1;
// A folder is a table of entries in a binary tree: +0 left and +2 right entry (in 4-byte units, 0 for none),
// +4 sector, +8 size, +0xC attributes (0x10 folder), +0xD name length, +0xE name. A table of 0xFF is empty.
constexpr uint32_t kEntryHead = 0xE;
constexpr uint8_t kFolder = 0x10;
constexpr uint32_t kMaxTable = 16 << 20;
constexpr size_t kMaxDirectoryDepth = 32;
using temp_recomp::storage::CompareDiscNames;
using temp_recomp::storage::UsesDiscAsciiCollation;

std::unique_ptr<Disc> g_mounted;
std::atomic<uint64_t> g_next_source_id{1};
thread_local temp_recomp::storage::ReadOnlyBlock g_disc_read_block;

}  // namespace

struct Disc::DirectoryScratch {
    std::vector<uint8_t> table;
    std::vector<bool> seen;
    std::vector<uint32_t> pending;
    std::vector<uint32_t> entries;
};

Disc::~Disc() {
    temp_recomp::storage::ClosePositionedReadFile(file_);
}

uint64_t Disc::ImageSize(std::error_code& error) const noexcept {
#ifdef _WIN32
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(reinterpret_cast<HANDLE>(file_), &size)) {
        error = {static_cast<int>(GetLastError()), std::system_category()};
        return 0;
    }
    const auto bytes = size.QuadPart;
#else
    struct stat info{};
    if (fstat(static_cast<int>(file_), &info) != 0) {
        error = {errno, std::generic_category()};
        return 0;
    }
    const auto bytes = info.st_size;
#endif
    if (bytes < 0) {
        error = std::make_error_code(std::errc::io_error);
        return 0;
    }
    error.clear();
    return static_cast<uint64_t>(bytes);
}

// Images are read-only. Tiny reads reuse one bounded block per reading thread;
// large/cross-block reads retain the direct path. Never serialize parallel readers.
uint32_t Disc::ReadAt(uint64_t at, void* out, uint32_t len) const {
    using temp_recomp::storage::ReadOnlyBlock;
    if (!len) return 0;
    if (!ReadOnlyBlock::CanBuffer(at, len)) return ReadPhysicalAt(at, out, len);
    auto bytes = g_disc_read_block.Borrow(source_id_, at, len);
    if (bytes.empty()) {
        bytes = g_disc_read_block.Fill(source_id_, at, len, [this](uint64_t start, void* destination, uint32_t size) {
            return ReadPhysicalAt(start, destination, size);
        });
        // A failed or short fill leaves the block invalid. Retry only the
        // original request so physical EOF has exactly its previous result.
        if (bytes.empty()) return ReadPhysicalAt(at, out, len);
    }
    auto host_write = temp_recomp::AdmitHostWrite(out, bytes.size());
    std::memcpy(out, bytes.data(), bytes.size());
    return static_cast<uint32_t>(bytes.size());
}

// Each physical read carries its own position; no shared file cursor or I/O lock.
uint32_t Disc::ReadPhysicalAt(uint64_t at, void* out, uint32_t len) const {
    // Overlapped reads retain admission until GetOverlappedResult completes.
    auto host_write=temp_recomp::AdmitHostWrite(out,len);
    return temp_recomp::storage::ReadPositionedFile(file_, at, out, len);
}

bool Disc::Open(const std::filesystem::path& path, std::string& error) {
    // Prepare the next mount before releasing the live handle or its index.
    Disc next;
    next.path_ = path;
    next.file_ = temp_recomp::storage::OpenPositionedReadFile(path);
    if (next.file_ == -1) {
        error = "cannot open the file";
        return false;
    }
    next.source_id_ = g_next_source_id.fetch_add(1, std::memory_order_relaxed);
    for (uint64_t base : kPartitions) {
        uint8_t volume[kSector];
        if (next.ReadAt(base + kVolume, volume, kSector) != kSector || std::memcmp(volume, kMagic, kMagicSize) != 0 ||
            std::memcmp(volume + 0x7EC, kMagic, kMagicSize) != 0)
            continue;
        next.base_ = base;
        uint32_t sector, size;
        std::memcpy(&sector, volume + 0x14, 4);
        std::memcpy(&size, volume + 0x18, 4);
        std::memcpy(&next.time_, volume + 0x1C, 8);
        next.root_.offset = base + uint64_t(sector) * kSector;
        next.root_.size = size;
        next.root_.dir = true;
        next.ascii_ordered_ = UsesDiscAsciiCollation();
        DirectoryScratch scratch;
        if (!next.ReadDir(next.root_, 0, scratch)) {
            error = "its folders cannot be read";
            return false;
        }
        using std::swap;
        swap(file_, next.file_);
        swap(source_id_, next.source_id_);
        swap(path_, next.path_);
        swap(base_, next.base_);
        swap(time_, next.time_);
        swap(directory_names_, next.directory_names_);
        swap(root_, next.root_);
        swap(ascii_ordered_, next.ascii_ordered_);
        return true;
    }
    error = "no Xbox disc image";
    return false;
}

bool Disc::ReadDir(Entry& dir, int depth, DirectoryScratch& scratch) {
    if (!dir.size) return true;
    if (depth > int(kMaxDirectoryDepth) || dir.size > kMaxTable) return false;
    auto& table = scratch.table;
    if (table.size() < dir.size) table.resize(dir.size);
    if (ReadAt(dir.offset, table.data(), dir.size) != dir.size) return false;
    auto& seen = scratch.seen;
    seen.assign(dir.size / 4 + 1, false);
    auto& todo = scratch.pending;
    todo.clear();
    todo.push_back(0);
    size_t name_bytes = 0;
    auto& entries = scratch.entries;
    entries.clear();
    while (!todo.empty()) {
        uint32_t at = todo.back();
        todo.pop_back();
        if (at + kEntryHead > dir.size || seen[at / 4]) continue;
        seen[at / 4] = true;
        uint16_t left, right;
        std::memcpy(&left, &table[at], 2);
        std::memcpy(&right, &table[at + 2], 2);
        if (left == 0xFFFF) continue;
        const uint8_t length = table[at + 0xD];
        if (at + kEntryHead + length > dir.size) continue;
        if (left) todo.push_back(uint32_t(left) * 4);
        if (right) todo.push_back(uint32_t(right) * 4);
        entries.push_back(at);
        name_bytes += size_t(length) + 1;
    }
    if (entries.empty()) return true;
    auto names = std::make_unique_for_overwrite<char[]>(name_bytes);
    auto* name_out = names.get();
    auto storage = std::make_unique<Entry[]>(entries.size());
    std::span<Entry> children(storage.get(), entries.size());
    for (size_t i = 0; i < children.size(); ++i) {
        const uint32_t at = entries[i];
        uint32_t sector, size;
        std::memcpy(&sector, &table[at + 4], 4);
        std::memcpy(&size, &table[at + 8], 4);
        const uint8_t attributes = table[at + 0xC], length = table[at + 0xD];
        auto& child = children[i];
        std::memcpy(name_out, &table[at + kEntryHead], length);
        name_out[length] = '\0';
        child.name = {name_out, length};
        name_out += size_t(length) + 1;
        child.offset = base_ + uint64_t(sector) * kSector;
        child.size = size;
        child.dir = (attributes & kFolder) != 0;
    }
    if (ascii_ordered_)
        std::sort(children.begin(), children.end(),
                  [](const Entry& a, const Entry& b) { return CompareDiscNames<true>(a.name, b.name) < 0; });
    else
        std::sort(children.begin(), children.end(),
                  [](const Entry& a, const Entry& b) { return CompareDiscNames<false>(a.name, b.name) < 0; });
    // Publish the stable name block before recursion reuses the scratch table.
    directory_names_.push_back(std::move(names));
    // Keep the read order across siblings.
    for (Entry& child : children)
        if (child.dir && !ReadDir(child, depth + 1, scratch)) return false;
    dir.child_count_ = static_cast<uint32_t>(children.size());
    dir.children_ = std::move(storage);
    return true;
}

const Disc::Entry* Disc::Find(const std::vector<std::string>& parts) const {
    temp_recomp::storage::DiscPath<Entry, kMaxDirectoryDepth> cursor(root_, ascii_ordered_ && UsesDiscAsciiCollation());
    for (const auto& part : parts)
        if (!cursor.Step(part)) return nullptr;
    return cursor.Current();
}

const Disc::Entry* Disc::Find(std::string_view path) const {
    temp_recomp::storage::DiscPath<Entry, kMaxDirectoryDepth> cursor(root_, ascii_ordered_ && UsesDiscAsciiCollation());
    while (!path.empty()) {
        const size_t separator = path.find('\\');
        if (!cursor.Step(path.substr(0, separator))) return nullptr;
        if (separator == std::string_view::npos) break;
        path.remove_prefix(separator + 1);
    }
    return cursor.Current();
}

uint32_t Disc::Read(const Entry& file, uint64_t pos, void* out, uint32_t len) const {
    if (file.dir || pos >= file.size) return 0;
    return ReadAt(file.offset + pos, out, uint32_t(std::min<uint64_t>(len, file.size - pos)));
}

bool Disc::CopyResident(const Entry& file, uint64_t pos, std::span<uint8_t> out) const noexcept {
    using temp_recomp::storage::ReadOnlyBlock;
    if (file.dir || pos >= file.size || out.empty() || out.size() > ReadOnlyBlock::kSmallRead ||
        out.size() > file.size - pos || file.offset > std::numeric_limits<uint64_t>::max() - pos)
        return false;
    const auto bytes = g_disc_read_block.Borrow(source_id_, file.offset + pos, uint32_t(out.size()));
    if (bytes.empty()) return false;
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return true;
}

bool Disc::Load(std::string_view path, std::vector<uint8_t>& out) const {
    const Entry* e = Find(path);
    if (!e || e->dir) return false;
    out.resize(e->size);
    return Read(*e, 0, out.data(), e->size) == e->size;
}

void MountDisc(std::unique_ptr<Disc> disc) { g_mounted = std::move(disc); }

const Disc* MountedDisc() { return g_mounted.get(); }

}  // namespace kernel
