include_guard(GLOBAL)

function(temp_recomp_add_game_source target disc)
    get_filename_component(sdk_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    # Keep the portable SHA-1 fallback available to standalone consumers.
    # A game that already links the same implementation resolves it there.
    add_library(${target} STATIC "${sdk_root}/src/storage/game_source.cpp"
        "${sdk_root}/src/runtime/console_sha1.cpp")
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PUBLIC "${sdk_root}/src/storage")
    target_link_libraries(${target} PRIVATE ${disc})
    if(WIN32)
        target_link_libraries(${target} PRIVATE bcrypt)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${target} PRIVATE -O2 -g -march=x86-64-v2 -fno-strict-aliasing)
        endif()
    endif()
endfunction()
