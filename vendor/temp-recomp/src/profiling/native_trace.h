// Optional retained Tracy client; no game addresses or GPU resource ownership.
#pragma once
// Moved from the bundled runtime/core/profile.h, including project updates.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#ifdef TEMP_RECOMP_TRACY
#include <cstdlib>
#include <charconv>
#include <cstdint>
#include <initializer_list>
#include <tracy/Tracy.hpp>
// Process-latched diagnostic policy. Only exact 0 suppresses high-volume HLE zones;
// default/unknown values retain detailed tracing. Renderer scopes stay enabled.
inline bool TempXbeHleZonesEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_TRACY_HLE");
        return !value || value[0] != '0' || value[1] != '\0';
    }();
    return enabled;
}
#define TEMP_XBE_ZONE(name) ZoneScopedN(name)
#define TEMP_XBE_HLE_ZONE(name) ZoneNamedN(___temp_xbe_hle_zone, name, TempXbeHleZonesEnabled())
#define TEMP_XBE_ZONE_TEXT(text, size) ZoneText(text, size)
// Decimal identities are also available through the existing CSV text export.
// Formatting runs only with an attached profiler; no new timing policy or storage.
#define TEMP_XBE_ZONE_ID(value) do { if (TracyIsConnected) { char ___temp_zone_id[32]; const auto ___temp_zone_end=std::to_chars(___temp_zone_id,___temp_zone_id+sizeof(___temp_zone_id),uint64_t(value)).ptr; ZoneText(___temp_zone_id,size_t(___temp_zone_end-___temp_zone_id)); } } while(false)
#define TEMP_XBE_FRAME() FrameMark
#else
#define TEMP_XBE_ZONE(name) ((void)0)
#define TEMP_XBE_HLE_ZONE(name) ((void)0)
#define TEMP_XBE_ZONE_TEXT(text, size) ((void)0)
#define TEMP_XBE_ZONE_ID(value) ((void)0)
#define TEMP_XBE_FRAME() ((void)0)
#endif

// Diagnostic occurrence identities only; no guest-memory reads or ownership proof.
// Default builds evaluate none of these arguments. Tests can supply their sink.
#if defined(TEMP_RECOMP_TRACE_CONSTANT_PRODUCERS) && TEMP_RECOMP_TRACE_CONSTANT_PRODUCERS && defined(TEMP_RECOMP_TRACY)
#define TEMP_XBE_CONSTANT_TRACE(name,...) do { \
    const bool ___temp_observe=TracyIsConnected; \
    ZoneNamedN(___temp_constant_zone,name,___temp_observe); \
    if(___temp_observe){ \
        char ___temp_text[48];char*___temp_next=___temp_text; \
        for(uint32_t ___temp_value:{__VA_ARGS__}){ \
            if(___temp_next!=___temp_text)*___temp_next++=' '; \
            ___temp_next=std::to_chars(___temp_next,___temp_text+sizeof(___temp_text),___temp_value).ptr; \
        } \
        ZoneTextV(___temp_constant_zone,___temp_text,size_t(___temp_next-___temp_text)); \
    } \
} while(false)
#else
#define TEMP_XBE_CONSTANT_TRACE(name,...) ((void)0)
#endif
#ifndef TEMP_XBE_CONSTANT_STORE
#define TEMP_XBE_CONSTANT_STORE(pc,address,header) TEMP_XBE_CONSTANT_TRACE("Native constant producer",uint32_t(pc),uint32_t(address),uint32_t(header))
#endif
#ifndef TEMP_XBE_CONSTANT_CONSUME
// route:0 scratch/root Walker,1 routed/external Walker,2 EndPush reader.
#define TEMP_XBE_CONSTANT_CONSUME(address,header,words,route) TEMP_XBE_CONSTANT_TRACE("Native constant consumption",uint32_t(address),uint32_t(header),uint32_t(words),uint32_t(route))
#endif
