#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

struct UnitRemainderRoutine {
    static constexpr uint32_t entry_bytes = 10, tail_bytes = 62;
    static constexpr uint32_t classifier_bytes = 140, status_bytes = 327, leaf_bytes = 14;
    uint32_t tail, descriptor, classes, save_mode, status_mode;
    uint32_t classifier, status, leaf;
};

inline std::optional<UnitRemainderRoutine> RecognizeUnitRemainder(const Analysis& analysis,
                                                               uint32_t entry) {
    namespace decoded = movie_wait_detail;
    using Routine = UnitRemainderRoutine;
    const decoded::Image image(analysis);
    const auto stub = image.Code(entry, Routine::entry_bytes);
    // mov edx, descriptor; jmp to the shared binary FP entry sequence.
    if (!decoded::Match(stub, Routine::entry_bytes, {1, 6}, 0x4c3b2c49f749d53cull)) return {};
    const auto descriptor = decoded::Word(stub, 1);
    const auto tail = decoded::Relative(stub, entry, 6);
    const auto prep = image.Code(tail, Routine::tail_bytes);
    // Frame, save-control mode, classifier and status calls, and original return.
    if (!decoded::Match(prep, Routine::tail_bytes, {20, 28, 40}, 0xd5f8e4073f4d024eull)) return {};
    const auto save_mode = decoded::Word(prep, 20);
    const auto classifier = decoded::Relative(prep, tail, 28);
    const auto status = decoded::Relative(prep, tail, 40);
    const auto classify = image.Code(classifier, Routine::classifier_bytes);
    constexpr uint32_t normal_status_bytes = 96;
    const auto finish = image.Code(status, normal_status_bytes);
    if (!decoded::Match(classify, Routine::classifier_bytes, {41}, 0x9badbd77109c09baull) ||
        !decoded::Match(finish, normal_status_bytes, {2}, 0xd9745d37a91c3780ull)) return {};
    const auto classes = decoded::Word(classify, 41);
    const auto status_mode = decoded::Word(finish, 2);

    const auto data = [&](uint32_t address, size_t size) -> decoded::Bytes {
        const auto* section = analysis.img.SectionAt(address);
        const auto offset = analysis.img.Offset(address);
        if (!section || offset < 0 || uint64_t(address) + size >
            uint64_t(section->va) + std::min(section->rsize, section->vsize) ||
            uint64_t(offset) + size > analysis.img.file.size()) return {};
        return std::span(analysis.img.file).subspan(size_t(offset), size);
    };
    const auto table = data(classes, 16);
    const auto identity = data(descriptor, 20);
    constexpr std::array<uint8_t, 5> name{4, 'f', 'm', 'o', 'd'};
    if (table.empty() || identity.empty() || table[8] != 0 || table[12] != 0 ||
        !std::equal(name.begin(), name.end(), identity.begin()) || identity[14] == 5 ||
        !image.WritableWord(save_mode) || !image.WritableWord(status_mode)) return {};
    const auto leaf = decoded::Word(identity, 16);
    if (!decoded::Match(image.Code(leaf, Routine::leaf_bytes), Routine::leaf_bytes, {}, 0xef39fc4af37a75a9ull) ||
        !image.Body(leaf, Routine::leaf_bytes) || !image.Body(classifier, Routine::classifier_bytes) ||
        !image.Body(status, Routine::status_bytes) || analysis.jump_tables.contains(classifier + 138) ||
        !image.CallAt(tail + 27, classifier) || !image.CallAt(tail + 39, status) ||
        !image.Instructions(entry, Routine::entry_bytes, true) || !image.Instructions(tail, Routine::tail_bytes, false) ||
        !image.HasOnlyHeadEntry(entry, Routine::entry_bytes) || !image.HasOnlyHeadEntry(tail, Routine::tail_bytes)) return {};

    const auto body = analysis.Body(entry);
    size_t instructions = 0;
    for (const auto [start, size] : {std::pair{entry, Routine::entry_bytes}, std::pair{tail, Routine::tail_bytes}}) {
        for (auto pc = start; pc - start < size; pc += analysis.InsnAt(pc)->len) {
            if (!std::binary_search(body.begin(), body.end(), pc)) return {};
            ++instructions;
        }
    }
    if (instructions != body.size()) return {};
    return Routine{tail, descriptor, classes, save_mode, status_mode, classifier, status, leaf};
}

} // namespace temp_recomp
