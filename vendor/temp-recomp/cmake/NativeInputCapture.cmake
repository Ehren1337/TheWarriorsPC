include_guard(GLOBAL)

# All observers share one callback TLS context. Keep the flags on the runtime
# and graphics bindings, away from generated CPU partitions.
function(temp_recomp_configure_input_capture target enabled guest_dispatch kernel_dispatcher renderer)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Input capture requires an existing native runtime target")
    endif()
    if(NOT enabled)
        return()
    endif()
    set(exports "${target}_kernel_dispatcher_exports")
    foreach(observer IN ITEMS "${guest_dispatch}" "${kernel_dispatcher}" "${renderer}" "${exports}")
        if(NOT TARGET "${observer}")
            message(FATAL_ERROR "Input capture requires the observer target: ${observer}")
        endif()
        target_compile_definitions(${observer} PRIVATE TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
    endforeach()

    get_filename_component(shared_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    # These sources share a capture-dependent Backend vtable.
    set_property(SOURCE "${shared_root}/src/adapters/xbox_d3d12_host.cpp"
        "${shared_root}/src/adapters/xbox_render_queue.cpp"
        "${shared_root}/src/adapters/xbox_graphics/xdk/d3d8.cpp" TARGET_DIRECTORY "${target}"
        APPEND PROPERTY COMPILE_DEFINITIONS TEMP_RECOMP_PRODUCER_INPUT_CAPTURE=1)
endfunction()
