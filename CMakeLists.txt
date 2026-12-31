cmake_minimum_required(VERSION 3.22)
set(IDF_TARGET esp32p4)
set(TAB5_UPSTREAM_VERSION "v2.5.1")
# Public title vX.Y.Z-G90-rN. Keep the signed app ID readable by G90.30.
set(G90_REVISION 31)
set(PROJECT_VER "${TAB5_UPSTREAM_VERSION}-G90.${G90_REVISION}")
include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
if(NOT "$ENV{IDF_VERSION}" STREQUAL "5.5.5")
    message(FATAL_ERROR "Select ESP-IDF v5.5.5 for this Tab5 release.")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/tools/dependencies.cmake")
# ESP-IDF stores absolute paths for local overrides. Seed a fresh checkout
# with the pinned graph and paths for this particular project and build.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.lock")
    configure_file(tools/dependencies.lock.in "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.lock" @ONLY)
endif()
idf_build_set_property(COMPILE_DEFINITIONS "-DLV_ATTRIBUTE_LARGE_RAM_ARRAY=EXT_RAM_BSS_ATTR" APPEND)
project(tab5_g90_rx)
