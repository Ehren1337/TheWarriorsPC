include_guard(GLOBAL)

function(temp_recomp_add_kernel_lifecycle target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC "${sdk_root}/src/runtime/kernel_lifecycle.cpp")
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
endfunction()

function(temp_recomp_link_kernel_lifecycle target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(adapter "${sdk_root}/src/adapters/xbox_xbe_recomp_boot.cpp")
    target_sources(${target} PRIVATE "${adapter}")
    set_property(SOURCE "${adapter}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS
        TEMP_RECOMP_LINK_KERNEL_IMAGE=1
        TEMP_RECOMP_LINK_GUEST_KERNEL_START=1
        TEMP_RECOMP_LINK_KERNEL_LAUNCH_STATE=1
        TEMP_RECOMP_LINK_KERNEL_LIFECYCLE=1)
    temp_recomp_add_kernel_lifecycle(${target}_kernel_lifecycle)
    target_link_libraries(${target} PRIVATE "$<LINK_ONLY:${target}_kernel_lifecycle>")
endfunction()
