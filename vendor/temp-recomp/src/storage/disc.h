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
// Xbox DVD file system images (.iso): a whole disc dump, its game partition behind the video one, or the game
// partition alone (xiso). Read only.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace kernel {

class Disc {
public:
    struct Entry {
        std::string_view name{""};  // owned by the mounted catalog
        uint64_t offset = 0;  // bytes into the image file; a folder's is its entry table
        uint32_t size = 0;
        uint32_t dir : 1 = false;

        std::span<const Entry> Children() const noexcept { return {children_.get(), child_count_}; }

    private:
        friend class Disc;
        // Directory links are 16-bit offsets. Pack the immutable child count
        // next to the directory flag and keep each folder in one exact array.
        uint32_t child_count_ : 31 = 0;
        std::unique_ptr<Entry[]> children_;
    };
    Disc() = default;
    Disc(const Disc&) = delete;
    Disc& operator=(const Disc&) = delete;
    ~Disc();
    // false with the reason when the file is no Xbox disc image
    bool Open(const std::filesystem::path& path, std::string& error);
    // from the root, any case, ".." steps up; null when missing
    const Entry* Find(const std::vector<std::string>& parts) const;
    const Entry* Find(std::string_view path) const;  // backslash separated
    // at a position in the file, from any thread; the count read, short at the file's end
    uint32_t Read(const Entry& file, uint64_t pos, void* out, uint32_t len) const;
    // Copies the complete span from this thread's existing block only.
    // A miss leaves the destination unchanged and issues no I/O.
    bool CopyResident(const Entry& file, uint64_t pos, std::span<uint8_t> out) const noexcept;
    bool Load(std::string_view path, std::vector<uint8_t>& out) const;
    uint64_t Time() const { return time_; }  // the volume's FILETIME, the only time the disc keeps
    const std::filesystem::path& Path() const { return path_; }
    uint64_t ImageSize(std::error_code& error) const noexcept;

private:
    uint32_t ReadAt(uint64_t at, void* out, uint32_t len) const;
    uint32_t ReadPhysicalAt(uint64_t at, void* out, uint32_t len) const;
    struct DirectoryScratch;
    bool ReadDir(Entry& dir, int depth, DirectoryScratch& scratch);

    intptr_t file_ = -1;  // HANDLE or fd
    uint64_t source_id_ = 0;  // distinguishes lifetimes even when a Disc address/handle is reused
    std::filesystem::path path_;
    uint64_t base_ = 0;  // the game partition
    uint64_t time_ = 0;
    // Each nonempty directory owns one name block for all its children.
    // The independent allocations keep views stable as the owner list grows.
    std::vector<std::unique_ptr<char[]>> directory_names_;
    Entry root_;
    bool ascii_ordered_ = false;
};

// D: from a disc image instead of a folder, set before Boot
void MountDisc(std::unique_ptr<Disc> disc);
const Disc* MountedDisc();

}  // namespace kernel
