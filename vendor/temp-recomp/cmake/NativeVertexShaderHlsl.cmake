include_guard(GLOBAL)

function(temp_recomp_add_vertex_shader_hlsl target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC
        "${sdk_root}/src/render/xbox_vertex_shader_hlsl.cpp"
        "${sdk_root}/src/render/xbox_fixed_vertex_hlsl.cpp"
    )
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PUBLIC "${sdk_root}/src/render")
    target_compile_definitions(${target} PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
endfunction()
