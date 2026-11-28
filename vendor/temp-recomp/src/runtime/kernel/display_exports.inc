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
std::atomic<uint32_t> saved_data_address{0};
}

uint32_t SavedDataAddress() { return saved_data_address; }
void SetSavedDataAddress(uint32_t surface) { saved_data_address = surface; }

// widescreen (a 4:3 output plays the console's 4:3), 480p
static uint32_t VideoFlags() { return (app::Widescreen() ? 0x00010000 : 0) | 0x00080000; }

KERNEL_EXPORT(24, ExQueryNonVolatileSetting, 5) {
    uint32_t index = a[0], type_out = a[1], value = a[2], len = a[3], result_len = a[4];
    uint32_t v = 0;
    switch (index) {
        case 7: v = 1; break;                      // XC_LANGUAGE english
        case 8: v = VideoFlags(); break;          // XC_VIDEO_FLAGS
        case 9: v = 0x00010001; break;             // XC_AUDIO_FLAGS stereo
        case 0x103: v = 0x00400100; break;         // XC_FACTORY_AV_REGION NTSC-M
        case 0x104: v = 1; break;                  // XC_FACTORY_GAME_REGION north america
        case 0x12: v = 1; break;                   // XC_DVD_REGION
        default: break;
    }
    if (value && len) std::memset(HostPtr(value), 0, len);
    if (index == 0xFFFF) {
        // the whole EEPROM image: user settings live at 0xC0 onwards
        if (type_out) W32(type_out, 3);  // REG_BINARY
        if (value && len >= 0x100) {
            W32(value + 0xE8, 1);                     // language
            W32(value + 0xEC, VideoFlags());          // video flags
            W32(value + 0xF0, 0x00010001);            // audio flags
            W32(value + 0x58, 0x00400100);            // factory video standard
            W32(value + 0x2C, 1);                     // factory game region
        }
        if (result_len) W32(result_len, 0x100);
        return kSuccess;
    }
    if (type_out) W32(type_out, 4);  // REG_DWORD
    if (value && len >= 4) W32(value, v);
    if (result_len) W32(result_len, 4);
    LOG_FIRST(32, "ExQueryNonVolatileSetting %X -> %X", index, v);
    return kSuccess;
}

KERNEL_EXPORT(1, AvGetSavedDataAddress, 0) { return SavedDataAddress(); }
KERNEL_EXPORT(4, AvSetSavedDataAddress, 1) {
    SetSavedDataAddress(a[0]);
    return 0;
}
KERNEL_EXPORT(2, AvSendTVEncoderOption, 4) {
    // AV_QUERY_AV_CAPABILITIES: component (HDTV) pack, NTSC-M, 60 Hz and the user video flags, which D3D filters its
    // mode list by; titles read the same flags through XGetVideoFlags and ask for a matching mode
    if (a[3]) W32(a[3], a[1] == 6 ? 0x00400104 | VideoFlags() : a[1] == 15 ? NativeDisplayField() : 0);
    return 0;
}
