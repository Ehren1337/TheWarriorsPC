include_guard(GLOBAL)

function(temp_recomp_link_kernel_rtl target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(exports "${target}_kernel_rtl")
    # Link the object directly so the guest export registrations run.
    add_library(${exports} OBJECT "${sdk_root}/src/runtime/kernel_rtl.cpp")
    target_compile_features(${exports} PRIVATE cxx_std_20)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${exports} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    target_link_libraries(${target} PRIVATE ${exports})
endfunction()
