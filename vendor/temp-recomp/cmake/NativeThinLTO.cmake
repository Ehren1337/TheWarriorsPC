# Opt-in compiler optimization;no runtime behavior or fast-math changes.
include_guard(GLOBAL)
function(temp_recomp_enable_native_thin_lto target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "ThinLTO needs an existing target")
    endif()
    if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "Native ThinLTO currently requires Windows x64 Clang and lld")
    endif()
    target_compile_options(${target} PRIVATE -flto=thin)
    # Match the native runtime's O2 level. Bound link workers;no disk LTO cache.
    target_link_options(${target} PRIVATE -O2 -flto=thin -fuse-ld=lld
        "SHELL:-Xlinker /opt:lldltojobs=2")
endfunction()
