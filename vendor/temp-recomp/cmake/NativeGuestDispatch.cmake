include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/NativeHostLog.cmake")

function(temp_recomp_add_guest_dispatch target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC "${sdk_root}/src/runtime/guest_dispatch.cpp"
        "${sdk_root}/src/runtime/xbox_kernel_ordinals.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_include_directories(${target} PUBLIC "${sdk_root}/src/runtime")
    target_link_libraries(${target} PRIVATE temp-recomp::host_log)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
endfunction()
