include_guard(GLOBAL)

function(temp_recomp_add_dxc_shader_compiler target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC "${sdk_root}/src/render/dxc_shader_compiler.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE NOMINMAX)
    target_include_directories(${target} PUBLIC "${sdk_root}/src/render")
endfunction()
