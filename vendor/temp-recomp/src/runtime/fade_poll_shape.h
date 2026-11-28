#pragma once

#include "queue_poll_shape.h"

namespace temp_recomp {

struct FadeWorkerShape {
    uint32_t release_return;
    uint32_t advance;
    uint32_t critical_offset;
    uint32_t begin_offset;
    uint32_t end_offset;
    uint32_t status_offset;
};

struct FadePollShape {
    uint32_t root_slot;
    uint32_t manager_offset;
    uint32_t channel_offset;
    uint32_t status_offset;
    uint32_t sleep_return;
    uint32_t kernel_return;
    uint32_t selector_slot = 0;
    uint32_t selector_target = 0;
};

template<class Reader>
std::optional<FadeWorkerShape> RecognizeFadeWorker(uint32_t entry, Reader& reader) {
    const auto body = reader.Code(entry, 105);
    if (body.size() != 105 ||
        !QueuePollHash(body, {1,13,51,68,75,80,94}, 0x3e1b62f1e58fd91eull) ||
        QueuePollWord(body, 1) != QueuePollWord(body, 80) ||
        !reader.Import(QueuePollWord(body, 13), 277) ||
        !reader.Import(QueuePollWord(body, 68), 294))
        return {};
    const uint32_t advance = entry + 55 + QueuePollWord(body, 51);
    const auto step = reader.Code(advance, 86);
    // The final step clears the flag, publishes the new gain and calls the
    // original voice callbacks before the worker releases its group lock.
    if (step.size() != 86 || !QueuePollHash(step, {}, 0x1d33816f3912ee40ull))
        return {};
    return FadeWorkerShape{entry + 72, advance, QueuePollWord(body, 29),
                           body[38], body[41], step[5]};
}

template<class Reader>
std::optional<uint32_t> RecognizeFadeDevice(uint32_t request, uint32_t attach,
                                           const FadeWorkerShape& worker, Reader& reader) {
    const auto start = reader.Code(request, 27);
    const auto bind = reader.Code(attach, 47);
    if (start.size() != 27 || !QueuePollHash(start, {}, 0x6d0a0638f4b9837eull) ||
        start[20] != worker.status_offset || bind.size() != 47 ||
        !QueuePollHash(bind, {1,18,31,38}, 0xff5fa2b0c982e824ull) ||
        QueuePollWord(bind, 9) != worker.critical_offset ||
        !reader.Import(QueuePollWord(bind, 18), 277) ||
        !reader.Import(QueuePollWord(bind, 38), 294))
        return {};
    return QueuePollWord(bind, 1);
}

template<class Reader>
std::optional<FadePollShape> RecognizeIndexedFadePoll(uint32_t resume, Reader& reader, uint32_t& sleep) {
    if (resume < 25 || resume > UINT32_MAX - 20)
        return {};
    const auto loop = reader.Code(resume - 25, 45);
    // The first call pumps the manager. The second path rechecks one constant
    // entry of the indexed status getter before repeating the original loop.
    if (loop.size() != 45 ||
        !QueuePollHash(loop.first(35), {2,14,21,27}, 0x59df1330cc23ee42ull) ||
        !QueuePollHash(loop.subspan(36), {1}, 0x4a247caea50e74fbull) ||
        loop[35] > 5 || QueuePollWord(loop, 2) != QueuePollWord(loop, 27))
        return {};
    const uint32_t pump = resume - 7 + QueuePollWord(loop, 14);
    const auto pump_entry = reader.Code(pump, 29);
    if (pump_entry.size() != 29 ||
        !QueuePollHash(pump_entry, {1,25}, 0xbe1e7462c2a23769ull) ||
        !reader.Import(QueuePollWord(pump_entry, 25), 277))
        return {};

    const uint32_t getter = resume + 16 + QueuePollWord(loop, 37);
    const auto head = reader.Code(getter, 16);
    if (head.size() != 16 || !QueuePollHash(head, {12}, 0xc874ed3586b3c052ull))
        return {};
    const uint32_t table = QueuePollWord(head, 12);
    if (!table || (table & 3) || table > UINT32_MAX - 24)
        return {};
    const uint32_t slot = table + 4 * loop[35];
    const auto entry = reader.Code(slot, 4);
    if (entry.size() != 4)
        return {};
    const uint32_t target = QueuePollWord(entry, 0);
    if (target < getter || target - getter < 16 || target - getter > 94)
        return {};
    const auto status = reader.Code(target, 12);
    if (status.size() != 12 || status[8] > 127 ||
        !QueuePollHash(status, {2}, 0x79bc917c58c569a5ull))
        return {};
    sleep = resume + QueuePollWord(loop, 21);
    // Bind the actual jump-table word again under the worker lock at runtime.
    return FadePollShape{QueuePollWord(loop, 2), loop[8], QueuePollWord(status, 2), status[8],
                         0, 0, slot, target};
}

template<class Reader>
std::optional<FadePollShape> RecognizeFadePoll(uint32_t resume, uint32_t parent, Reader& reader,
                                              bool include_experimental = true) {
    uint32_t sleep = 0;
    const auto indexed = RecognizeIndexedFadePoll(resume, reader, sleep);
    if (!indexed && !include_experimental)
        return {};
    FadePollShape shape = indexed.value_or(FadePollShape{});
    if (!indexed && resume >= 24) {
        const auto loop = reader.Code(resume - 24, 44);
        if (loop.size() == 44 && QueuePollHash(loop, {1,13,20,26,36}, 0x1cd2dea29299781eull)) {
            // This form pumps the manager and then rechecks a selector
            // against the corresponding channel status after Sleep returns.
            const uint32_t getter_entry = resume + 16 + QueuePollWord(loop, 36);
            const auto getter = reader.Code(getter_entry, 100);
            if (getter.size() != 100 ||
                !QueuePollHash(getter, {12,17}, 0x88ab2456e8748326ull))
                return {};
            const auto table = QueuePollWord(getter, 12);
            if (table > UINT32_MAX - 8)
                return {};
            const uint32_t root = QueuePollWord(loop, 1);
            if (root != QueuePollWord(loop, 26))
                return {};
            shape = {root, loop[7], QueuePollWord(getter, 44), getter[50],
                     0, 0, table + 8, getter_entry + 42};
            sleep = resume + QueuePollWord(loop, 20);
        }
    }
    if (!indexed && !shape.root_slot) {
        // This leaf returns a previously sampled flag. Admit it only when
        // its caller is the verified pump-and-recheck loop.
        if (resume < 21 || parent < 31)
            return {};
        const auto leaf = reader.Code(resume - 21, 25);
        const auto loop = reader.Code(parent - 31, 35);
        if (leaf.size() != 25 || !QueuePollHash(leaf, {2,17}, 0xd885822236d0559full) ||
            loop.size() != 35 || parent + QueuePollWord(loop, 27) != resume - 21)
            return {};
        const bool register_arg = QueuePollHash(loop, {2,13,19,27}, 0xbe2ccb366f60bef0ull);
        if (!register_arg && !QueuePollHash(loop, {1,13,19,27}, 0x9f3568fe42fe62ccull))
            return {};
        const uint32_t root = QueuePollWord(loop, register_arg ? 2 : 1);
        if (root != QueuePollWord(loop, 19) || loop[25] != loop[register_arg ? 8 : 7])
            return {};
        shape = {root, loop[25], QueuePollWord(leaf, 2), leaf[9], 0, 0};
        sleep = resume + QueuePollWord(leaf, 17);
    }
    if (!shape.root_slot || (shape.root_slot & 3) || (shape.channel_offset & 3) ||
        shape.channel_offset > 0x10000)
        return {};
    const auto wrapper = reader.Code(sleep, 14);
    if (wrapper.size() != 14 || !QueuePollHash(wrapper, {7}, 0xf3618caf7774db32ull))
        return {};
    const uint32_t sleep_ex = sleep + 11 + QueuePollWord(wrapper, 7);
    const auto ex = reader.Code(sleep_ex, 82);
    if (ex.size() != 82 || !QueuePollHash(ex, {14,45}, 0x22f2f4f0115bf5a4ull) ||
        !reader.Import(QueuePollWord(ex, 45), 99))
        return {};
    shape.sleep_return = sleep + 11;
    shape.kernel_return = sleep_ex + 49;
    return shape;
}

} // namespace temp_recomp

