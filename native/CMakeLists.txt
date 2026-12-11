cmake_minimum_required(VERSION 3.24)
project(warriors_native LANGUAGES C CXX)
get_filename_component(GAME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
# The shared SDK beside this folder, else beside its parent
set(default_sdk "${GAME_ROOT}/../temp-recomp")
if(NOT EXISTS "${default_sdk}/cmake/NativeXboxRuntime.cmake")
    set(default_sdk "${GAME_ROOT}/../../temp-recomp")
endif()
set(TEMP_RECOMP_DIR "${default_sdk}" CACHE PATH "Existing shared Xbox runtime")
include("${TEMP_RECOMP_DIR}/cmake/NativeXboxRuntime.cmake")
include("${TEMP_RECOMP_DIR}/cmake/KeyboardPad.cmake")
temp_add_native_xbox_game(warriors_retail
    XBE "${GAME_ROOT}/assets/retail/default.xbe"
    CONFIG "${GAME_ROOT}/config/retail/game.toml"
    GENERATED "${GAME_ROOT}/build/retail/generated"
    OUTPUT_DIRECTORY "${GAME_ROOT}/build/retail/Release"
    HOST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/game_info.cpp")
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/game_info.cpp" APPEND PROPERTY
    INCLUDE_DIRECTORIES "${TEMP_RECOMP_DIR}/src/input")
target_link_libraries(warriors_retail PRIVATE "$<LINK_ONLY:temp-recomp::keyboard_pad>")
file(MAKE_DIRECTORY "${GAME_ROOT}/build/retail/Release")
configure_file("${GAME_ROOT}/config/keyboard.ini"
    "${GAME_ROOT}/build/retail/Release/keyboard.ini" COPYONLY)
