include_guard(GLOBAL)

function(temp_recomp_link_kernel_delay_exports target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(delay "${target}_kernel_delay_exports")
    # Link the object directly so registration runs even without host callers.
    add_library(${delay} OBJECT "${sdk_root}/src/runtime/kernel_delay_exports.cpp")
    target_compile_features(${delay} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${delay} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${delay})
endfunction()
