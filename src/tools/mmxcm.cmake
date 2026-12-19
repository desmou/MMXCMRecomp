# The port's targets, included by the generated build with
# -DWIIKIT_EXTRA=<this file>: the game's own layer linked into wiiboot.
target_sources(wiiboot PRIVATE ${CMAKE_CURRENT_LIST_DIR}/mmxcm.cpp)
set(mmxcm_app_name "Mega Man X Command Mission")
target_compile_definitions(wiiboot PRIVATE WIIKIT_APP_NAME="${mmxcm_app_name}")

if(WIN32)
    enable_language(RC)
    target_sources(wiiboot PRIVATE "${CMAKE_CURRENT_LIST_DIR}/windows.rc")
    target_include_directories(wiiboot PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    target_link_options(wiiboot PRIVATE -static)
    add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:SDL3::SDL3-shared>" "$<TARGET_FILE_DIR:wiiboot>" VERBATIM)
    set(graphics_backend graphics_menu_win.cpp)
    set(radar_backend radar_window_win.cpp)
    set(graphics_libraries gdi32 user32)
    set(radar_libraries gdi32 user32)
else()
    # Linux: FreeType draws the quick menu's labels in the font Fontconfig picks, and
    # the Treasure Radar's screen is a window of SDL's own.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MMXCM_FONTS REQUIRED IMPORTED_TARGET freetype2 fontconfig)
    set(graphics_backend graphics_menu_linux.cpp)
    set(radar_backend radar_window_sdl.cpp)
    set(graphics_libraries PkgConfig::MMXCM_FONTS)
    set(radar_libraries)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/radar.cmake")
add_library(mmxcm-radar-link STATIC ${CMAKE_CURRENT_LIST_DIR}/radar_link.cpp
    ${CMAKE_CURRENT_LIST_DIR}/${radar_backend})
add_library(mmxcm-graphics STATIC ${CMAKE_CURRENT_LIST_DIR}/graphics_menu.cpp ${CMAKE_CURRENT_LIST_DIR}/difficulty.cpp
    ${CMAKE_CURRENT_LIST_DIR}/rewards.cpp ${CMAKE_CURRENT_LIST_DIR}/game_prompts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/graphics_layout.cpp ${CMAKE_CURRENT_LIST_DIR}/${graphics_backend})
foreach(target mmxcm-radar-link mmxcm-graphics)
    target_include_directories(${target} PRIVATE "${WIIKIT_RUNTIME}")
endforeach()
target_link_libraries(mmxcm-radar-link PRIVATE mmxcm-radar SDL3::SDL3 ${radar_libraries})
target_link_libraries(mmxcm-graphics PRIVATE SDL3::SDL3 ${graphics_libraries})
target_link_libraries(wiiboot mmxcm-radar-link mmxcm-graphics)
target_compile_options(wiikit_hw PRIVATE "$<$<CONFIG:Release>:-O3>")
