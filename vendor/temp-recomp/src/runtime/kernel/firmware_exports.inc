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

namespace {

using LaunchPage = std::array<char, temp_recomp::LaunchPageBytes>;

bool CopyLaunchPage(uint32_t address, LaunchPage& contents) {
    mem::BackingLease backing;
    if (!backing.Contains(address, contents.size())) return false;
    std::memcpy(contents.data(), HostPtr(address), contents.size());
    return true;
}

}  // namespace

KERNEL_EXPORT(49, HalReturnToFirmware, 1) {
    const uint32_t action = a[0];
    LOGI("HalReturnToFirmware(%u): the title asked to leave", action);
    if (action == 2) {
        const uint32_t page = R32(g_launch_data_page_va);
        if (page) {
            LaunchPage contents;
            if (!CopyLaunchPage(page, contents)) {
                LOGE("HalReturnToFirmware: launch page %08X is not backed", page);
                Shutdown(1);
            }
            // The image name occupies up to 520 bytes after two guest words.
            const auto first = contents.begin() + 8;
            const std::string path(first, std::find(first, first + 520, '\0'));
            if (const char* exe = ImageExe(path)) {
                LOGI("relaunching into %s", path.c_str());
                Relaunch(exe, {contents.data(), contents.size()});
            }
            LOGW("HalReturnToFirmware: %s is no recompiled image", path.c_str());
        }
    }
    LogGuestStack(ctx, 256);
    Shutdown(0);
}

KERNEL_EXPORT(360, HalInitiateShutdown, 0) { Shutdown(0); }

KERNEL_EXPORT(358, HalIsResetOrShutdownPending, 0) {
    return temp_recomp::ResetOrShutdownPending();
}
