#pragma once

#include "movie_wait_recognition.h"

#include <utility>

namespace temp_recomp {

// These offsets are relative to the recognized library bodies.
struct DecimalCoefficientRoutine {
    static constexpr uint32_t first_digit = 39;
    static constexpr uint32_t normalization_entry = 172;
    static constexpr uint32_t coefficient_bytes = 206;
    static constexpr uint32_t shift_bytes = 46;
    static constexpr uint32_t add_bytes = 94;
    static constexpr uint32_t word_bytes = 33;

    uint32_t entry;
    uint32_t shift;
    uint32_t add;
    uint32_t add_word;
};

inline std::optional<DecimalCoefficientRoutine> RecognizeDecimalCoefficient(const Analysis& analysis,
                                                                             uint32_t entry) {
    namespace decode = movie_wait_detail;
    const decode::Image image(analysis);
    using Routine = DecimalCoefficientRoutine;
    const auto coefficient=image.Code(entry,Routine::coefficient_bytes);
    if (!decode::Match(coefficient,Routine::coefficient_bytes,{49,55,65,71,98,176},0xd1f38c0e0bd2fc65ull))
        return std::nullopt;
    if (!image.Body(entry,Routine::coefficient_bytes) || !image.HasOnlyHeadEntry(entry,Routine::coefficient_bytes))
        return std::nullopt;

    const uint32_t shift=decode::Relative(coefficient,entry,49);
    const uint32_t add=decode::Relative(coefficient,entry,65);
    for (uint32_t site : {48u,54u,70u,175u})
        if (!image.CallAt(entry+site,shift)) return std::nullopt;
    for (uint32_t site : {64u,97u})
        if (!image.CallAt(entry+site,add)) return std::nullopt;

    const auto shift_code=image.Code(shift,Routine::shift_bytes);
    const auto add_code=image.Code(add,Routine::add_bytes);
    if (!decode::Match(shift_code,Routine::shift_bytes,{},0x801f488a47029f7dull) ||
        !decode::Match(add_code,Routine::add_bytes,{16,36,60,84},0xace8a1653bd95d52ull))
        return std::nullopt;
    const uint32_t add_word=decode::Relative(add_code,add,16);
    for (uint32_t site : {15u,35u,59u,83u})
        if (!image.CallAt(add+site,add_word)) return std::nullopt;
    if (!decode::Match(image.Code(add_word,Routine::word_bytes),Routine::word_bytes,{},0xdb91a5636f9be617ull))
        return std::nullopt;

    for (const auto [function,bytes] : {std::pair{shift,Routine::shift_bytes},std::pair{add,Routine::add_bytes},
                                        std::pair{add_word,Routine::word_bytes}})
        if (!image.Body(function,bytes) || !image.HasOnlyHeadEntry(function,bytes))
            return std::nullopt;
    return DecimalCoefficientRoutine{entry,shift,add,add_word};
}

struct DecimalProductRoutine {
    static constexpr uint32_t first_column = 194;
    static constexpr uint32_t product_bytes = 546;
    static constexpr uint32_t add_bytes = 33;
    static constexpr uint32_t left_bytes = 46;
    static constexpr uint32_t right_bytes = 45;

    uint32_t entry, add, left, right;
};

inline std::optional<DecimalProductRoutine> RecognizeDecimalProduct(const Analysis& analysis, uint32_t entry) {
    namespace decode = movie_wait_detail;
    using Routine = DecimalProductRoutine;
    const decode::Image image(analysis);
    const auto product = image.Code(entry, Routine::product_bytes);
    if (!decode::Match(product, Routine::product_bytes, {248, 319, 384}, 0xaba732720879fc65ull) ||
        !image.Body(entry, Routine::product_bytes) || !image.HasOnlyHeadEntry(entry, Routine::product_bytes))
        return std::nullopt;

    const uint32_t add = decode::Relative(product, entry, 248);
    const uint32_t left = decode::Relative(product, entry, 319);
    const uint32_t right = decode::Relative(product, entry, 384);
    if (!image.CallAt(entry + 247, add) || !image.CallAt(entry + 318, left) || !image.CallAt(entry + 383, right))
        return std::nullopt;
    if (!decode::Match(image.Code(add, Routine::add_bytes), Routine::add_bytes, {}, 0xdb91a5636f9be617ull) ||
        !decode::Match(image.Code(left, Routine::left_bytes), Routine::left_bytes, {}, 0x801f488a47029f7dull) ||
        !decode::Match(image.Code(right, Routine::right_bytes), Routine::right_bytes, {}, 0x41dcdbd7ca4160e9ull))
        return std::nullopt;
    for (const auto [function, bytes] : {std::pair{add, Routine::add_bytes}, std::pair{left, Routine::left_bytes},
                                        std::pair{right, Routine::right_bytes}})
        if (!image.Body(function, bytes) || !image.HasOnlyHeadEntry(function, bytes)) return std::nullopt;
    return Routine{entry, add, left, right};
}

}
