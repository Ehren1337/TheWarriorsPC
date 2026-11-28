include_guard(GLOBAL)

# Source kits ship these libraries and signature tables separately from the
# historical runtime. Developer checkouts retain the original import paths.
function(temp_recomp_xbox_source_dependencies result)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(dependencies "${root}/vendor/xbox-dependencies")
    if(NOT IS_DIRECTORY "${dependencies}")
        set(dependencies "${root}/vendor/xbox-xbe-recomp")
    endif()
    set(${result} "${dependencies}" PARENT_SCOPE)
endfunction()
