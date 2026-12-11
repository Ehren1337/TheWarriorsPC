// Guest function indexing carried forward from the modified XboxXBERecomp
// runtime/cpu/dispatch.cpp, including project compact-table and continuation work.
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
#pragma once

#include "compact_function_table.h"
#include "continuation_addresses.h"
#include "generated_function_map.h"

#include <cstdint>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace temp_recomp {

// Publish before guest execution starts. Readers share immutable state.
// A failed Reset leaves the previous index usable.
template<class Function>
class GuestDispatchIndex {
public:
    template<class Mapping>
    void Reset(uint32_t low, uint32_t high, std::span<const Mapping> mappings,
               std::span<const uint32_t> continuations, bool try_ordered_map = false) {
        if (high < low) throw std::invalid_argument("Invalid dispatch address range");

        GuestDispatchIndex next;
        next.low_ = low;
        next.high_ = high;
        const auto address = [](const Mapping& value) { return value.guest; };
        const auto function = [](const Mapping& value) { return value.host; };
        if (!try_ordered_map || !next.compact_.TryResetOrdered(low, high, mappings, address, function))
            next.compact_.Reset(low, high, mappings, address, function);

        for (const auto& mapping : mappings) {
            if (!next.InRange(mapping.guest)) continue;
            if (mapping.resume_esp_from_ebp) {
                next.resume_stacks_[mapping.guest] = mapping.resume_esp_from_ebp;
            } else {
                next.resume_stacks_.erase(mapping.guest);
            }
        }
        next.continuations_.Reset(low, high, continuations);
        *this = std::move(next);
    }

    // The compiler emits a unique, in-range guest address for every host slot.
    // Borrow that read-only function array for the lifetime of the executable.
    void ResetGenerated(uint32_t low, uint32_t high, const GeneratedFunctionMap<Function>& mapping,
                        std::span<const uint32_t> continuations) {
        if (high < low || mapping.addresses.size() != mapping.functions.size())
            throw std::invalid_argument("Invalid generated dispatch map");
        GuestDispatchIndex next;
        next.low_ = low;
        next.high_ = high;
        if (!next.compact_.TryResetGenerated(low, high, mapping.addresses, mapping.functions))
            throw std::invalid_argument("Invalid generated dispatch addresses");
        for (const auto& stack : mapping.resume_stacks) {
            if (!next.InRange(stack.guest) || !stack.offset)
                throw std::invalid_argument("Invalid generated resume stack");
            next.resume_stacks_[stack.guest] = stack.offset;
        }
        next.continuations_.Reset(low, high, continuations);
        *this = std::move(next);
    }

    Function Find(uint32_t guest) const noexcept {
        return compact_.Find(guest);
    }

    bool IsContinuation(uint32_t guest) const noexcept {
        return continuations_.Contains(guest);
    }

    // Zero means resume using the current ESP. Nonzero offsets are relative
    // to guest EBP. The Xbox adapter reads the saved ESP using guest memory.
    int32_t ResumeStackOffset(uint32_t guest) const {
        const auto found = resume_stacks_.find(guest);
        return found == resume_stacks_.end() ? 0 : found->second;
    }

    size_t FunctionStorageBytes() const noexcept { return compact_.AllocatedBytes(); }

private:
    bool InRange(uint32_t guest) const noexcept {
        return guest >= low_ && guest < high_;
    }

    CompactFunctionTable<Function> compact_;
    ContinuationAddresses continuations_;
    std::unordered_map<uint32_t, int32_t> resume_stacks_;
    uint32_t low_ = 0;
    uint32_t high_ = 0;
};

} // namespace temp_recomp
