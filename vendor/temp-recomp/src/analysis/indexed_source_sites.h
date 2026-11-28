#pragma once

#include "analysis.h"

#include <istream>
#include <optional>

namespace temp_recomp {

struct IndexedSourceSite {
    uint32_t callee;
    bool access_recipe;
};

inline std::optional<std::map<uint32_t, IndexedSourceSite>>
ReadIndexedSourceSites(std::istream& input, const Analysis& analysis) {
    std::map<uint32_t, IndexedSourceSite> result;
    for (;;) {
        input >> std::ws;
        if (input.eof() && !input.bad()) return result;
        uint32_t site, callee, next, recipe;
        if (!(input >> site >> callee >> next >> recipe) || !site || recipe > 1 || result.size() >= 4096)
            return {};
        const auto* code = analysis.InsnAt(site);
        if (!code || code->flow != Flow::Call || code->target != callee || callee == next ||
            uint64_t(site) + code->len != next || !analysis.functions.contains(callee) ||
            analysis.cfg.hooks.contains(site) || analysis.nonlocal_calls.contains(site) ||
            (recipe && analysis.cfg.trace.contains(callee)) ||
            !result.emplace(site, IndexedSourceSite{callee, recipe == 1}).second)
            return {};
    }
}

} // namespace temp_recomp
