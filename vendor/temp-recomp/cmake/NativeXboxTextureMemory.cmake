include_guard(GLOBAL)

function(temp_recomp_link_xbox_texture_memory target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(texture_memory "${target}_xbox_texture_memory")
    add_library(${texture_memory} OBJECT "${sdk_root}/src/render/xbox_texture_memory.cpp")
    target_compile_features(${texture_memory} PRIVATE cxx_std_20)
    if(WIN32)
        target_compile_definitions(${texture_memory} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${texture_memory} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    endif()
    set_property(SOURCE "${sdk_root}/src/render/xbox_texture_bridge.cpp"
        "${sdk_root}/vendor/xbox-xbe-recomp/runtime/gpu/texture.cpp"
        TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_LINK_XBOX_TEXTURE_MEMORY=1)
    target_link_libraries(${target} PRIVATE ${texture_memory})
endfunction()
