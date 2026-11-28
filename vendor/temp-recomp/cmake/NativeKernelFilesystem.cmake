include_guard(GLOBAL)

function(temp_recomp_add_kernel_filesystem target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    # Include the object even if no host startup call references it. Its static
    # registration supplies the guest I/O ordinals.
    add_library(${target} OBJECT "${sdk_root}/src/runtime/kernel_filesystem.cpp")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
endfunction()
