include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/NativeHostLog.cmake")

function(temp_recomp_add_guest_memory target)
    get_filename_component(TEMP_GUEST_MEMORY_ROOT "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC
        "${TEMP_GUEST_MEMORY_ROOT}/src/runtime/guest_memory.cpp"
        "${TEMP_GUEST_MEMORY_ROOT}/src/runtime/guest_virtual_memory_calls.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_include_directories(${target} PUBLIC "${TEMP_GUEST_MEMORY_ROOT}/src/runtime")
    target_link_libraries(${target} PRIVATE temp-recomp::host_log)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
endfunction()

function(temp_recomp_link_kernel_memory_exports target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(exports "${target}_kernel_memory_exports")
    add_library(${exports} OBJECT "${sdk_root}/src/runtime/kernel_memory_exports.cpp")
    target_compile_features(${exports} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${exports} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${exports})
endfunction()
