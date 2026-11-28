include_guard(GLOBAL)

# All observers share one callback TLS context. Enabling only the GPU writers
# produces an apparently empty service journal instead of observing the kernel.
# Keep flags local to these runtime sources, away from generated CPU partitions.
# A legacy SDK directory is needed only when the consumer embeds those sources.
function(temp_recomp_configure_input_capture target legacy_sdk enabled)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Input capture requires an existing native runtime target")
    endif()
    if(NOT enabled)
        return()
    endif()
    if(NOT legacy_sdk AND (ARGC LESS 6 OR NOT TARGET "${target}_kernel_dispatcher_exports"))
        message(FATAL_ERROR "Native input capture requires the standalone runtime targets")
    endif()
    get_filename_component(shared_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    # These sources share a capture-dependent Backend vtable.
    set_property(SOURCE "${shared_root}/src/adapters/xbox_d3d12_host.cpp"
        "${shared_root}/src/adapters/xbox_render_queue.cpp"
        "${shared_root}/src/adapters/xbox_graphics/xdk/d3d8.cpp" TARGET_DIRECTORY "${target}"
        APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    if(legacy_sdk)
        set_property(SOURCE "${legacy_sdk}/runtime/xdk/d3d8.cpp" TARGET_DIRECTORY "${target}"
            APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endif()
    if(ARGC GREATER 5)
        target_compile_definitions(${ARGV5} PRIVATE TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    else()
        set_property(SOURCE "${shared_root}/src/render/d3d12.cpp"
            "${shared_root}/src/render/render_thread.cpp"
            "${shared_root}/src/render/vertex_assembly.cpp" TARGET_DIRECTORY "${target}"
            APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endif()
    if(TARGET "${target}_kernel_dispatcher_exports")
        target_compile_definitions(${target}_kernel_dispatcher_exports PRIVATE TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    else()
        set_property(SOURCE "${legacy_sdk}/runtime/kernel/xboxkrnl.cpp" TARGET_DIRECTORY "${target}"
            APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endif()
    if(ARGC GREATER 3)
        target_compile_definitions(${ARGV3} PRIVATE TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    else()
        set_property(SOURCE "${legacy_sdk}/runtime/cpu/dispatch.cpp" TARGET_DIRECTORY "${target}"
            APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endif()
    if(ARGC GREATER 4)
        target_compile_definitions(${ARGV4} PRIVATE TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    else()
        set_property(SOURCE "${legacy_sdk}/runtime/kernel/objects.cpp" TARGET_DIRECTORY "${target}"
            APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endif()
endfunction()
