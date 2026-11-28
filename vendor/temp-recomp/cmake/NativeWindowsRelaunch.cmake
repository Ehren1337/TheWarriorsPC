include_guard(GLOBAL)

function(temp_recomp_add_windows_relaunch target)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(${target} STATIC "${sdk_root}/src/runtime/windows_relaunch.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_link_libraries(${target} PRIVATE user32)
endfunction()
