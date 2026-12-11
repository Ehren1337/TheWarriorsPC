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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

// A route sends one mono plane to a later mix-input voice. The voices are
// ordered by object ID, and the caller holds the mixer lock throughout.
template<class Voice>
class AudioRouteMix {
    static constexpr std::size_t none = std::numeric_limits<std::size_t>::max();

    struct Node {
        Voice* voice;
        std::size_t parent = none;
        std::size_t slot = none;
        uint32_t children = 0;
        bool mix_input;
        bool clear_send = false;
    };

    std::vector<Node> nodes_;
    std::vector<std::size_t> order_;
    std::vector<std::size_t> available_;
    std::vector<float> buses_;

public:
    template<class Voices, class Output, class IsMixInput, class RenderVoice>
    void Render(Voices& voices, Output output, uint32_t frames,
                IsMixInput is_mix_input, RenderVoice render_voice) {
        if (!frames) return;
        nodes_.clear();
        order_.clear();
        available_.clear();
        for (auto& [object, voice] : voices)
            nodes_.push_back({.voice = &voice, .mix_input = is_mix_input(voice)});
        for (auto& node : nodes_) {
            if (!node.voice->output) continue;
            const auto parent = std::lower_bound(nodes_.begin(), nodes_.end(), node.voice->output,
                [](const Node& peer, uint32_t object) { return peer.voice->obj < object; });
            if (parent == nodes_.end() || parent->voice->obj != node.voice->output || !parent->mix_input)
                throw std::invalid_argument("Native mix-input route owner is missing");
            node.parent = std::size_t(parent - nodes_.begin());
            ++parent->children;
        }
        bool needs_silence = false;
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].children) continue;
            needs_silence |= nodes_[i].mix_input;
            order_.push_back(i);
        }
        for (std::size_t i = 0; i < order_.size(); ++i) {
            const auto parent = nodes_[order_[i]].parent;
            if (parent != none && --nodes_[parent].children == 0) order_.push_back(parent);
        }
        if (order_.size() != nodes_.size())
            throw std::invalid_argument("Cyclic native audio output route");

        // A bus's lifetime starts at its first writer and ends after its
        // reader runs. Assign the outgoing bus before freeing the input so
        // the mixer never reads and writes the same plane in a single call.
        std::size_t slots = 0;
        for (const auto index : order_) {
            auto& node = nodes_[index];
            if (node.parent != none) {
                auto& parent = nodes_[node.parent];
                if (parent.slot == none) {
                    if (available_.empty()) {
                        parent.slot = slots++;
                    } else {
                        parent.slot = available_.back();
                        available_.pop_back();
                    }
                    node.clear_send = true;
                }
            }
            if (node.slot != none) available_.push_back(node.slot);
        }

        const std::size_t planes = slots + needs_silence;
        if (planes > buses_.max_size() / frames)
            throw std::length_error("Native mix-input storage exceeds capacity");
        buses_.resize(planes * frames);
        const float* silence = nullptr;
        if (needs_silence) {
            auto* plane = buses_.data() + slots * frames;
            std::fill_n(plane, frames, 0.0f);
            silence = plane;
        }
        for (const auto index : order_) {
            const auto& node = nodes_[index];
            const float* input = node.slot == none ? (node.mix_input ? silence : nullptr)
                                                   : buses_.data() + node.slot * frames;
            float* send = node.parent == none ? nullptr
                                               : buses_.data() + nodes_[node.parent].slot * frames;
            if (node.clear_send) std::fill_n(send, frames, 0.0f);
            render_voice(*node.voice, output, frames, input, send);
        }
    }
};

}  // namespace temp_recomp
