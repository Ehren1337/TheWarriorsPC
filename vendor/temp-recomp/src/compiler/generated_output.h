#pragma once
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include "../storage/atomic_file_output.h"

namespace temp_recomp {

class GeneratedOutputError : public std::runtime_error {
public:
    GeneratedOutputError(const std::filesystem::path& path, const std::string& detail)
        : std::runtime_error(Message(path, detail)) {}
private:
    static std::string Message(const std::filesystem::path& path, const std::string& detail) {
        const auto utf8 = path.u8string();
        return "Generated output \"" + std::string(utf8.begin(), utf8.end()) + "\": " + detail;
    }
};

namespace generated_output_detail {
inline bool Matches(const std::filesystem::path& path, std::string_view expected) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        (!error && status.type() == std::filesystem::file_type::not_found)) return false;
    if (error) throw GeneratedOutputError(path, "cannot inspect destination: " + error.message());
    if (!std::filesystem::is_regular_file(status))
        throw GeneratedOutputError(path, "destination is not a regular file");

    std::ifstream input(path, std::ios::binary);
    if (!input) throw GeneratedOutputError(path, "cannot open existing file for comparison");
    std::array<char, 65536> block;
    size_t offset = 0;
    while (offset < expected.size()) {
        const auto bytes = std::min(block.size(), expected.size() - offset);
        input.read(block.data(), static_cast<std::streamsize>(bytes));
        if (input.bad() || (input.fail() && !input.eof()))
            throw GeneratedOutputError(path, "reading existing file failed");
        if (static_cast<size_t>(input.gcount()) != bytes ||
            std::memcmp(block.data(), expected.data() + offset, bytes) != 0) return false;
        offset += bytes;
    }
    char extra;
    if (input.get(extra)) return false;
    if (input.bad() || !input.eof()) throw GeneratedOutputError(path, "reading existing file failed");
    return true;
}

} // namespace generated_output_detail

inline void WriteGeneratedContents(std::ostream& output, std::string_view text,
                                   const std::filesystem::path& destination) {
    try {
        WriteFileContentsChecked(output, text);
    } catch (const AtomicFileOutputError& failure) {
        throw GeneratedOutputError(destination, failure.what());
    }
}

// Returns false only for identical bytes, preserving rebuild-sensitive mtimes.
// Changed files are fully written,flushed and closed before same-directory
// replacement. This is per-file publication,not a whole-generation transaction
// or a guarantee of power-loss durability. Callers must invalidate their build
// receipt on any failure,including a failure after earlier files were replaced.
inline bool WriteGeneratedOutput(const std::filesystem::path& path, std::string_view text) {
    if (generated_output_detail::Matches(path, text)) return false;
    try {
        ReplaceFileContents(path, text);
    } catch (const AtomicFileOutputError& failure) {
        throw GeneratedOutputError(path, failure.what());
    }
    return true;
}

} // namespace temp_recomp
