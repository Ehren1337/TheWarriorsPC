#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

struct PlainDecimalCall {
    static constexpr uint32_t caller_bytes = 92;
    static constexpr uint32_t call_offset = 78;
    static constexpr uint32_t powers_bytes = 168;
    static constexpr uint32_t format_bytes = 24;
    static constexpr uint32_t classification_bytes = 116;
    static constexpr uint32_t jump_bytes = 48;
    uint32_t caller, converter, locale, point, ctype, classification, format, positive, negative, jump;
    std::vector<std::pair<uint32_t,uint16_t>> originals;
};

namespace plain_decimal_detail {
using movie_wait_detail::Bytes;
using movie_wait_detail::Image;
using movie_wait_detail::Match;
using movie_wait_detail::Relative;
using movie_wait_detail::Word;

enum class Body { Ordinary, Classify, Format, Lex, Scale };
struct Function {
    int32_t offset;
    uint16_t size;
    uint64_t hash;
    Body kind = Body::Ordinary;
};

// Relative layouts of the verified CRT objects. Absolute addresses are bound
// from the wrapper and validated at every reference in the matched routines.
inline constexpr Function older[] = {
    {0, 133, 0x935ab5b0f5f16dfbull},
    {133, 33, 0x46bf170a0979edc8ull, Body::Classify},
    {4803, 49, 0x772e800b40aa69f2ull},
    {4852, 1, 0xaf647e4c8602ffd2ull},
    {4853, 77, 0xda870a650f1df375ull},
    {4930, 114, 0xe0894f0329011f9eull},
    {5044, 27, 0x08d5b5f01c69e574ull},
    {5071, 25, 0xa842288f5c6cc702ull},
    {5096, 123, 0x8b5e9488540ea17dull},
    {5219, 344, 0x7c18bdfa07f497d0ull},
    {5563, 22, 0x78f627ceaaa78691ull, Body::Format},
    {5697, 1095, 0x267dd9d656f81e9cull, Body::Lex},
    {8947, 33, 0xdb91a5636f9be617ull},
    {8980, 94, 0x415728f6a727a6d6ull},
    {9074, 46, 0x801f488a47029f7dull},
    {9120, 45, 0x41dcdbd7ca4160e9ull},
    {9165, 206, 0x339aaa4916ef75b3ull},
    {9371, 546, 0x28cd61639ea87b0full},
    {9917, 118, 0x02369512442f50d3ull, Body::Scale},
};
inline constexpr Function newer[] = {
    {-133, 33, 0x46bf170a0979edc8ull, Body::Classify},
    {0, 133, 0xba6580ec05e20b37ull},
    {4517, 50, 0x2e6cc41ee190be43ull},
    {4567, 77, 0xb3578fe7c4c7be91ull},
    {4644, 114, 0xe0894f0329011f9eull},
    {4758, 27, 0x08d5b5f01c69e574ull},
    {4785, 25, 0xa842288f5c6cc702ull},
    {4810, 123, 0x8b5e9488540ea17dull},
    {4933, 344, 0x7c18bdfa07f497d0ull},
    {5277, 22, 0x78f627ceaaa78691ull, Body::Format},
    {7529, 1095, 0xd74f0bf736e74f09ull, Body::Lex},
    {10648, 33, 0xdb91a5636f9be617ull},
    {10681, 94, 0x415728f6a727a6d6ull},
    {10775, 46, 0x801f488a47029f7dull},
    {10821, 45, 0x41dcdbd7ca4160e9ull},
    {10866, 206, 0x339aaa4916ef75b3ull},
    {12641, 546, 0x1d3c235a3edf0ce6ull},
    {13187, 118, 0x02369512442f50d3ull, Body::Scale},
};

inline Bytes Data(const xbe::Image& image, uint32_t address, size_t count) {
    const auto* section = image.SectionAt(address);
    const auto offset = image.Offset(address);
    if (!section || !(section->flags & xbe::kPreload) || offset < 0 ||
        uint64_t(address) + count > uint64_t(section->va) + section->rsize ||
        uint64_t(offset) + count > image.file.size()) return {};
    return std::span(image.file).subspan(size_t(offset), count);
}

inline bool CheckLex(const Analysis& analysis, uint32_t at, Bytes bytes, uint64_t hash, PlainDecimalCall& call) {
    if (!Match(bytes, 1095, {96,119,195,271,302,327,373,413,438,505,533,734,758,806,830}, hash))
        return false;
    for (auto pos : {119,195,271,373}) if (Word(bytes,pos) != call.point) return false;
    for (auto pos : {302,413,505,734,806}) if (Word(bytes,pos) != call.locale) return false;
    for (auto pos : {327,438,533,758,830}) if (Word(bytes,pos) != call.ctype) return false;
    call.jump = Word(bytes,96);
    constexpr std::array<uint32_t,12> targets{100,180,255,297,386,503,551,625,592,723,709,657};
    const auto table = Data(analysis.img, call.jump, PlainDecimalCall::jump_bytes);
    const auto entries = analysis.jump_tables.find(at + 93);
    if (table.empty() || entries == analysis.jump_tables.end() || entries->second.table != call.jump ||
        entries->second.targets.size() != targets.size() || analysis.cfg.switches.contains(at + 93)) return false;
    for (size_t i=0; i<targets.size(); ++i)
        if (Word(table, i*4) != at+targets[i] || entries->second.targets[i] != at+targets[i]) return false;
    return true;
}

inline std::optional<PlainDecimalCall> MatchVariant(const Analysis& analysis, const Image& image,
        PlainDecimalCall call, uint32_t classifier, std::span<const Function> variant) {
    for (const auto& function : variant) {
        const uint32_t at = call.converter + uint32_t(function.offset);
        const auto bytes = image.Code(at, function.size);
        if (bytes.size() != function.size) return std::nullopt;

        switch (function.kind) {
        case Body::Classify:
            if (at != classifier || Word(bytes,17) != call.ctype ||
                !Match(bytes,function.size,{17},function.hash)) return std::nullopt;
            break;
        case Body::Format:
            if (!Match(bytes,function.size,{1},function.hash)) return std::nullopt;
            call.format = Word(bytes,1);
            break;
        case Body::Lex:
            if (!CheckLex(analysis,at,bytes,function.hash,call)) return std::nullopt;
            break;
        case Body::Scale:
            if (!Match(bytes,function.size,{8,28},function.hash)) return std::nullopt;
            call.positive = Word(bytes,8);
            call.negative = Word(bytes,28);
            break;
        case Body::Ordinary:
            if (!Match(bytes,function.size,{},function.hash)) return std::nullopt;
            break;
        }
        if (!image.Body(at,function.size)) return std::nullopt;
        call.originals.emplace_back(at,function.size);
    }
    const auto& src = analysis.img;
    if (!Match(Data(src,call.classification,call.classification_bytes),call.classification_bytes,{},0xe2b78bfc9593e355ull) ||
        !Match(Data(src,call.format,call.format_bytes),call.format_bytes,{},0x0c6c73db0463367eeull) ||
        !Match(Data(src,call.positive,call.powers_bytes),call.powers_bytes,{},0x65ec185fbe941995ull) ||
        !Match(Data(src,call.negative,call.powers_bytes),call.powers_bytes,{},0xd11954b459e0771bull)) return std::nullopt;
    return call;
}
}  // namespace plain_decimal_detail

inline std::optional<PlainDecimalCall> RecognizePlainDecimalCall(const Analysis& analysis, uint32_t entry) {
    using namespace plain_decimal_detail;
    const Image image(analysis);
    constexpr auto size = PlainDecimalCall::caller_bytes;
    const auto bytes = image.Code(entry,size);
    if (!Match(bytes,size,{12,26,36,79},0x46a0daeec9bf9c3dull) ||
        !image.Body(entry,size) || !image.HasOnlyHeadEntry(entry,size)) return std::nullopt;

    const auto classifier = Relative(bytes,entry,26);
    PlainDecimalCall call{};
    call.caller = entry;
    call.converter = Relative(bytes,entry,79);
    call.locale = Word(bytes,12);
    call.point = call.locale + 4;
    call.ctype = Word(bytes,36);
    if (call.ctype + 8 != call.locale || !image.CallAt(entry+25,classifier) ||
        !image.CallAt(entry+call.call_offset,call.converter) ||
        !image.WritableWord(call.locale) || !image.WritableWord(call.ctype) ||
        !analysis.img.Read32(call.ctype, call.classification)) return std::nullopt;
    if (auto detected = MatchVariant(analysis,image,call,classifier,older)) return detected;
    return MatchVariant(analysis,image,std::move(call),classifier,newer);
}

}  // namespace temp_recomp
