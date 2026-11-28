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

// sec is an XBE section header, +0x18 its reference count
KERNEL_EXPORT(327, XeLoadSection, 1) {
    uint32_t sec = a[0];
    uint32_t refs = R32(sec + 0x18);
    if (refs == 0) {
        if (!g_image) return kUnsuccessful;
        uint32_t va = R32(sec + 4), vsize = R32(sec + 8), raw = R32(sec + 12), rsize = R32(sec + 16);
        using SectionLoad = temp_recomp::XbeSectionLoad;
        const auto result = temp_recomp::LoadXbeSection(*g_image, va, vsize, raw, rsize,
            [](uint32_t address, uint32_t bytes) -> std::span<uint8_t> {
                if (!mem::Commit(address, bytes)) return {};
                return {static_cast<uint8_t*>(HostPtr(address)), bytes};
            });
        switch (result) {
        case SectionLoad::InvalidRange: return kInvalidParameter;
        case SectionLoad::CommitFailed: return kNoMemory;
        case SectionLoad::ReadFailed: return kUnsuccessful;
        case SectionLoad::Loaded: break;
        }
        LOGI("XeLoadSection %s at %08X", ReadCString(R32(sec + 0x14)).c_str(), va);
    }
    W32(sec + 0x18, refs + 1);
    return kSuccess;
}

KERNEL_EXPORT(328, XeUnloadSection, 1) {
    uint32_t sec = a[0];
    uint32_t refs = R32(sec + 0x18);
    if (!refs) return kInvalidParameter;
    W32(sec + 0x18, refs - 1);
    return kSuccess;
}
