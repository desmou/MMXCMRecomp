include(ExternalProject)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Build just the GBA core. Keep upstream's CMake options and install rules in
# a separate build tree from the recompiled GameCube game.
set(mgba_root "${CMAKE_CURRENT_BINARY_DIR}/mgba")
set(mgba_archive "https://codeload.github.com/mgba-emu/mgba/tar.gz/26b7884bc25a5933960f3cdcd98bac1ae14d42e2")
set(MMXCM_MGBA_ARCHIVE "${mgba_archive}" CACHE STRING "URL or local path to the pinned mGBA source archive")
enable_language(C)
set(mgba_platform "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
if(WIN32)
    list(APPEND mgba_platform "-DCMAKE_RC_COMPILER=${CMAKE_RC_COMPILER}")
    set(mgba_libraries ws2_32 shlwapi)
endif()
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    # The external core can also have a cache from the portable folder's old drive.
    list(APPEND mgba_platform --fresh)
endif()
if(CMAKE_CROSSCOMPILING)
    list(APPEND mgba_platform -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY)
endif()
ExternalProject_Add(mmxcm-mgba
    EXCLUDE_FROM_ALL TRUE
    URL "${MMXCM_MGBA_ARCHIVE}"
    URL_HASH SHA256=9475c26e9fa2f4b30c07ab6636e4b0a5b62e4baee2109ede7b2fecc52edae366
    SOURCE_DIR "${mgba_root}/source" BINARY_DIR "${mgba_root}/build"
    CMAKE_ARGS -DLIBMGBA_ONLY=ON -DM_CORE_GB=OFF -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 ${mgba_platform}
        "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
    BUILD_BYPRODUCTS "${mgba_root}/build/libmgba.a" INSTALL_COMMAND "")
add_library(mmxcm-radar STATIC EXCLUDE_FROM_ALL "${CMAKE_CURRENT_LIST_DIR}/radar.cpp")
add_dependencies(mmxcm-radar mmxcm-mgba)
target_include_directories(mmxcm-radar PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_include_directories(mmxcm-radar SYSTEM PRIVATE "${mgba_root}/source/include" "${mgba_root}/build/include")
target_compile_definitions(mmxcm-radar PRIVATE M_CORE_GBA)
target_link_libraries(mmxcm-radar PRIVATE "${mgba_root}/build/libmgba.a" ${mgba_libraries})
