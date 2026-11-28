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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/crt_strings.cpp.
// Automatically bound strict CRT shape. Locale-sensitive execution stays original.
#include "xdk/hle.h"
#include "../crt_case_call.h"

#if defined(HAS_TEMP_CrtAsciiCompare) && HAS_TEMP_CrtAsciiCompare && \
    defined(HAS_TEMP_CrtCompareLocale) && HAS_TEMP_CrtCompareLocale
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_CrtAsciiCompare));
X86_FUNC(GUEST(TEMP_CrtAsciiCompare)) {
    temp_recomp::CallGuestCrtCaseCompare<
        SYM(TEMP_CrtCompareLocale), GUEST_ORIG(TEMP_CrtAsciiCompare)>(ctx, base);
}
#endif
