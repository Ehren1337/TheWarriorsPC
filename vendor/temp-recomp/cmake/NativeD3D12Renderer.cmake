include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/XboxSourceDependencies.cmake")

# Compile the SDK renderer independently from the Xbox API bindings. The
# consumer supplies address services only when it uses legacy inputs.
function(temp_recomp_add_d3d12_renderer target)
    if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "The native D3D12 renderer currently needs Windows and Clang")
    endif()
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(render "${sdk_root}/src/render")
    temp_recomp_xbox_source_dependencies(xbox_dependencies)
    set(imgui "${xbox_dependencies}/contrib/imgui")

    # Keep the original object link semantics for games and SDK consumers.
    add_library(${target} OBJECT
        "${render}/d3d12.cpp" "${render}/render_thread.cpp"
        "${render}/vertex_assembly.cpp" "${render}/native_shader_state.cpp"
        "${render}/xbox_texture_memory.cpp"
        "${render}/xbox_vertex_program_source.cpp"
        "${imgui}/imgui.cpp" "${imgui}/imgui_draw.cpp"
        "${imgui}/imgui_tables.cpp" "${imgui}/imgui_widgets.cpp"
        "${imgui}/backends/imgui_impl_win32.cpp" "${imgui}/backends/imgui_impl_dx12.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS TEMP_RECOMP_LINK_VERTEX_SHADER_HLSL=1
        TEMP_RECOMP_LINK_PIXEL_SHADER_HLSL=1 TEMP_RECOMP_LINK_D3D12_BOOTSTRAP=1)
    target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
    target_include_directories(${target} PUBLIC "${render}" PRIVATE "${sdk_root}/src/profiling")
    target_include_directories(${target} SYSTEM PRIVATE "${imgui}")

    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/NativeVertexShaderHlsl.cmake")
    temp_recomp_add_vertex_shader_hlsl(${target}_vertex_shader_hlsl)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/NativePixelShaderHlsl.cmake")
    temp_recomp_add_pixel_shader_hlsl(${target}_pixel_shader_hlsl ${target}_vertex_shader_hlsl)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/NativeD3D12Bootstrap.cmake")
    temp_recomp_add_d3d12_bootstrap(${target}_bootstrap)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/D3DShaderCache.cmake")
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/NativeHostLog.cmake")
    target_link_libraries(${target} PRIVATE ${target}_pixel_shader_hlsl ${target}_bootstrap
        temp-recomp::d3d_shader_cache temp-recomp::host_log d3d12 dxgi dxguid d3dcompiler user32 dwmapi)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/NativeTargetShaders.cmake")
    temp_recomp_configure_target_shaders(${target} "${sdk_root}")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/native-target-shaders/${target}")
endfunction()

