include_guard(GLOBAL)

# Xbox signature tables and third-party libraries used by the scanner/recompiler.
function(temp_recomp_xbox_source_dependencies result)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set(dependencies "${root}/vendor/xbox-dependencies")
    if(NOT IS_DIRECTORY "${dependencies}")
        message(FATAL_ERROR "Missing Xbox dependencies: ${dependencies}")
    endif()
    set(${result} "${dependencies}" PARENT_SCOPE)
endfunction()
