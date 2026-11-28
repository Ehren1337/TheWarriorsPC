// Cache only immutable facts about the linked executable, never live game state.
#pragma once
namespace temp_recomp {
// Predicate must depend exclusively on fixed symbol identities or generated
// constexpr bindings/ABI maps. Guest bytes, mappings, runtime dispatch tables,
// renderer readiness and other mutable state must not use this helper.
// A false result remains false; C++ retries an initializer that throws.
template<bool (*Predicate)()> bool NativeStaticLinkIdentity() {
    static_assert(Predicate != nullptr, "A static link predicate is required");
    static const bool valid = Predicate();
    return valid;
}
} // namespace temp_recomp
