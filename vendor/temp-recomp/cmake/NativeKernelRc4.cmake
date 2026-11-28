include_guard(GLOBAL)

function(temp_recomp_link_kernel_rc4 target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(rc4 "${target}_kernel_rc4")
    add_library(${rc4} OBJECT "${sdk_root}/src/runtime/console_rc4.cpp"
        "${sdk_root}/src/runtime/kernel_rc4.cpp")
    target_compile_features(${rc4} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${rc4} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${rc4})
endfunction()
