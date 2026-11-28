#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace temp_recomp {

class AtomicFileOutputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

namespace file_output_detail {

// Each writer exclusively creates its own sibling directory. Cleanup removes
// only that directory's one temporary file and the now-empty directory.
class TemporaryOutput {
    std::filesystem::path directory_, file_;
public:
    explicit TemporaryOutput(const std::filesystem::path& destination) {
        static std::atomic<uint64_t> sequence{0};
        for (unsigned attempt = 0; attempt < 256; ++attempt) {
            auto candidate = destination.parent_path() /
                (".temp-recomp-write-" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            auto file = candidate / "contents";
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                directory_ = std::move(candidate);
                file_ = std::move(file);
                return;
            }
            if (error && error != std::errc::file_exists)
                throw AtomicFileOutputError("cannot create temporary output: " + error.message());
        }
        throw AtomicFileOutputError("no unused temporary output directory");
    }
    ~TemporaryOutput() {
        std::error_code ignored;
        std::filesystem::remove(file_, ignored);
        std::filesystem::remove(directory_, ignored);
    }
    TemporaryOutput(const TemporaryOutput&) = delete;
    TemporaryOutput& operator=(const TemporaryOutput&) = delete;
    const std::filesystem::path& File() const noexcept { return file_; }
};

}  // namespace file_output_detail

inline void WriteFileContentsChecked(std::ostream& output, std::string_view bytes) {
    try {
        for (size_t offset = 0; offset < bytes.size();) {
            const auto count = std::min<size_t>(65536, bytes.size() - offset);
            output.write(bytes.data() + offset, static_cast<std::streamsize>(count));
            if (!output) throw AtomicFileOutputError("writing temporary output failed");
            offset += count;
        }
        output.flush();
        if (!output) throw AtomicFileOutputError("flushing temporary output failed");
    } catch (const std::ios_base::failure& failure) {
        throw AtomicFileOutputError("writing temporary output failed: " + std::string(failure.what()));
    }
}

// Publish only after the replacement is closed successfully, on the same
// filesystem as the destination. This does not guarantee power-loss durability.
inline void ReplaceFileContents(const std::filesystem::path& path, std::string_view bytes) {
    file_output_detail::TemporaryOutput temporary(path);
    std::ofstream output(temporary.File(), std::ios::binary);
    if (!output) throw AtomicFileOutputError("cannot open temporary output");
    WriteFileContentsChecked(output, bytes);
    output.close();
    if (!output) throw AtomicFileOutputError("closing temporary output failed");
    std::error_code error;
    std::filesystem::rename(temporary.File(), path, error);
    if (error) throw AtomicFileOutputError("replacing destination failed: " + error.message());
}

}  // namespace temp_recomp
