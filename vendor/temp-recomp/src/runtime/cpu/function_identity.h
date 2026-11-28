#pragma once
#include <type_traits>

// Windows ThinLTO can fold a direct weak-alias comparison to false although
// the final linked addresses are equal. Observe the selected function pointer
// at runtime;do not infer native replacement identity from IR symbol names.
template<class Function>
inline bool x86_linked_function_equal(Function*selected,Function*expected) noexcept{
    static_assert(std::is_function_v<Function>);
    Function*volatile resolved=selected;
    return resolved==expected;
}
