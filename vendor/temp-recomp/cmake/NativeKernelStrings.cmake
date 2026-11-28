include_guard(GLOBAL)

function(temp_recomp_link_kernel_strings target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(strings "${target}_kernel_strings")
    # Link the object directly so registration runs even without host callers.
    add_library(${strings} OBJECT "${sdk_root}/src/runtime/kernel_strings.cpp")
    target_compile_features(${strings} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${strings} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${strings})
endfunction()
