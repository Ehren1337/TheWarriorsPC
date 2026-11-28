include_guard(GLOBAL)

function(temp_recomp_link_kernel_io_completion target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(io_completion "${target}_kernel_io_completion")
    # Link the object directly so registration runs even without host callers.
    add_library(${io_completion} OBJECT "${sdk_root}/src/runtime/kernel_io_completion.cpp")
    target_compile_features(${io_completion} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${io_completion} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${io_completion})
endfunction()
