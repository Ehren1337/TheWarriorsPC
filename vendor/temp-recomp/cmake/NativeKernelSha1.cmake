include_guard(GLOBAL)

function(temp_recomp_link_kernel_sha1 target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(sha1 "${target}_kernel_sha1")
    # Explicitly link the registration object so guest ordinals register at startup.
    add_library(${sha1} OBJECT "${sdk_root}/src/runtime/console_sha1.cpp"
        "${sdk_root}/src/runtime/kernel_sha1.cpp")
    target_compile_features(${sha1} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${sha1} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${sha1})
endfunction()
