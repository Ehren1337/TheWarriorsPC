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
// Native filesystem implementation behind the reviewed XAPI utility mount.
// Each runtime's data directory already owns a private utility volume. No raw
// disk or FATX metadata is invented for this host filesystem volume.
namespace {
uint32_t UtilityMountError(const std::error_code& error) {
    if (error == std::errc::no_space_on_device) return 0xC000007F;
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted)
        return kAccessDenied;
    if (error == std::errc::not_a_directory) return 0xC0000103;
    if (error == std::errc::no_such_file_or_directory) return kObjectPathNotFound;
    return kUnsuccessful;
}

bool UtilityReparsePoint(const fs::path& path, std::error_code& error) {
    const auto type = fs::symlink_status(path, error);
    if (error) return false;
    if (fs::is_symlink(type)) return true;
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = std::error_code(int(GetLastError()), std::system_category());
        return false;
    }
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return true;
#endif
    return false;
}
}  // namespace

uint32_t MountUtilityDrive(bool clean) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    constexpr char device[] = "\\DEVICE\\HARDDISK0\\PARTITION5";
    constexpr char link[] = "\\??\\Z:";
    const auto mapped = g_devices.find(device);
    if (mapped == g_devices.end() || g_hdd_root.empty()) return kObjectPathNotFound;
    std::error_code error;
    const auto parent = fs::canonical(g_hdd_root, error);
    if (error) return UtilityMountError(error);
    const auto root = fs::absolute(mapped->second, error).lexically_normal();
    if (error) return UtilityMountError(error);
    // Check the resolved absolute target before creating or recursively clearing
    // anything. A modified mapping, junction or symlink must not reach saves,
    // the disc, or a directory outside this runtime's configured utility root.
    if (root != g_hdd_root / "Z") return kAccessDenied;
    fs::create_directory(root, error);
    if (error) return UtilityMountError(error);
    if (UtilityReparsePoint(root, error)) return kAccessDenied;
    if (error) return UtilityMountError(error);
    const auto resolved = fs::canonical(root, error);
    if (error) return UtilityMountError(error);
    if (resolved.parent_path() != parent || resolved.filename() != "Z") return kAccessDenied;
    if (!fs::is_directory(resolved, error)) return error ? UtilityMountError(error) : 0xC0000103;
    const auto capacity = fs::space(resolved, error);
    if (error) return UtilityMountError(error);
    if (capacity.capacity == uintmax_t(-1)) return kUnsuccessful;
    if (clean) {
        // Preflight the complete tree. Refuse reparse points instead of following
        // them during recursive removal, including Windows directory junctions.
        fs::recursive_directory_iterator it(resolved, error), end;
        while (!error && it != end) {
            if (UtilityReparsePoint(it->path(), error)) return kAccessDenied;
            if (error) break;
            const auto item = fs::canonical(it->path(), error);
            if (error) break;
            const auto relative = item.lexically_relative(resolved);
            if (relative.empty() || *relative.begin() == "..") return kAccessDenied;
            it.increment(error);
        }
        if (error) return UtilityMountError(error);
        g_links.erase(link);
        fs::directory_iterator entries(resolved, error), last;
        while (!error && entries != last) {
            const auto item = entries->path();
            entries.increment(error);
            if (!error) fs::remove_all(item, error);
        }
        if (error) return UtilityMountError(error);
    }
    g_links[link] = "\\Device\\Harddisk0\\Partition5";
    LOGI("files: utility volume %s mounted%s", resolved.string().c_str(), clean ? " after clearing cache" : " with cache retained");
    return kSuccess;
}
