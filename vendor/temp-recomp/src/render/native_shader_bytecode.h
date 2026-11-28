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
// Owns compiled shader data and the adapter's existing semantic key index.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>

namespace temp_recomp {

template<class CompiledShader>
class NativeShaderBytecode {
    using Compiled = std::unordered_map<uint64_t, CompiledShader>;

public:
    using Entry = typename Compiled::value_type;

private:
    // Compiled entries are never erased. Node addresses stay valid during
    // rehash, and the variant index is destroyed before the compiled owners.
    Compiled compiled_;
    std::unordered_map<uint64_t, const Entry*> variants_;

public:
    NativeShaderBytecode() = default;
    NativeShaderBytecode(const NativeShaderBytecode&) = delete;
    NativeShaderBytecode& operator=(const NativeShaderBytecode&) = delete;

    std::size_t Size() const noexcept { return compiled_.size(); }
    std::size_t VariantCount() const noexcept { return variants_.size(); }

    const Entry* FindCompiled(uint64_t digest) const noexcept {
        const auto found = compiled_.find(digest);
        return found == compiled_.end() ? nullptr : std::addressof(*found);
    }

    CompiledShader& GetOrAddCompiled(uint64_t digest) {
        return compiled_.try_emplace(digest).first->second;
    }

    const CompiledShader& AddCompiled(uint64_t digest, CompiledShader&& shader) {
        return compiled_.try_emplace(digest, std::move(shader)).first->second;
    }

    const Entry* FindVariant(uint64_t key) const noexcept {
        const auto found = variants_.find(key);
        return found == variants_.end() ? nullptr : found->second;
    }

    const Entry* BindVariant(uint64_t key, uint64_t digest) {
        const auto* entry = FindCompiled(digest);
        if (!entry) return nullptr;
        variants_.insert_or_assign(key, entry);
        return entry;
    }
};

} // namespace temp_recomp
