#include "xbe_file.h"
#include "xbe_image.h"

#include <fstream>
#include <iterator>
#include <limits>

namespace xbe {

bool LoadFile(const std::filesystem::path& path, Image& image, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open";
        return false;
    }

    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 0) {
        // Streams can refuse the seek or report zero despite readable bytes.
        input.clear();
        return image.Parse(std::vector<uint8_t>(std::istreambuf_iterator<char>(input), {}), error);
    }
    std::vector<uint8_t> bytes;
    if (std::uintmax_t(size) > bytes.max_size() ||
        std::uintmax_t(size) > std::uintmax_t((std::numeric_limits<std::streamsize>::max)())) {
        error = "cannot determine a supported executable size";
        return false;
    }

    if (!input.seekg(0)) {
        error = "cannot seek to executable data";
        return false;
    }
    bytes.resize(static_cast<size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        error = "cannot read complete executable";
        return false;
    }
    if (input.peek() != std::char_traits<char>::eof() || input.bad()) {
        error = "cannot confirm executable size after reading";
        return false;
    }
    return image.Parse(std::move(bytes), error);
}

} // namespace xbe
