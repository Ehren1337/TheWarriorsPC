#pragma once

#include <filesystem>
#include <string>

namespace xbe {

struct Image;

// Read a known-size executable into the buffer that the parser will own.
bool LoadFile(const std::filesystem::path& path, Image& image, std::string& error);

} // namespace xbe
