# Nintendo Switch homebrew shell.
#
# Shell-test build (first device test, stub engine_api, no game data read):
#   cmake -S platforms/switch -B build-switch-shell \
#     -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
#     -DKRKR_SWITCH=ON -DKRKR_SWITCH_SHELL_TEST=ON \
#     -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-switch-shell -j
#
# This file intentionally does not pull the vcpkg manifest. The full Switch
# build needs a Maitetsu-only dependency profile from devkitPro portlibs plus
# explicit stubs/removals for heavy desktop/mobile dependencies. See
# README.md in this directory and the audit report.

cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(maitetsu_switch_shell CXX)
endif()

option(KRKR_SWITCH "Build the Nintendo Switch homebrew shell" OFF)
option(KRKR_SWITCH_SHELL_TEST "Link the shell-test engine_api stub" OFF)
if(NOT KRKR_SWITCH)
    return()
endif()

find_package(SDL2 REQUIRED)

set(MAITETSU_SWITCH_SOURCES main.cpp)
if(KRKR_SWITCH_SHELL_TEST)
    list(APPEND MAITETSU_SWITCH_SOURCES engine_api_stub.cpp)
endif()

add_executable(maitetsu_switch ${MAITETSU_SWITCH_SOURCES})
target_compile_features(maitetsu_switch PRIVATE cxx_std_17)
if(DEFINED ENV{DEVKITPRO})
    set(MAITETSU_DEVKITPRO "$ENV{DEVKITPRO}")
else()
    set(MAITETSU_DEVKITPRO "/opt/devkitpro")
endif()
target_include_directories(maitetsu_switch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../bridge/engine_api/include
    ${MAITETSU_DEVKITPRO}/portlibs/switch/include
    ${MAITETSU_DEVKITPRO}/libnx/include
)
target_compile_definitions(maitetsu_switch PRIVATE KRKR_SWITCH=1)
if(KRKR_SWITCH_SHELL_TEST)
    target_compile_definitions(maitetsu_switch PRIVATE KRKR_SWITCH_SHELL_TEST=1)
endif()

if(TARGET engine_api AND NOT KRKR_SWITCH_SHELL_TEST)
    # Plugins register themselves before main(); nothing refers to them, so the linker has to be told to keep them.
    get_property(MAITETSU_PLUGINS GLOBAL PROPERTY KRKR2_PLUGIN_TARGETS)
    foreach(_plugin ${MAITETSU_PLUGINS})
        target_link_libraries(maitetsu_switch PRIVATE -Wl,--whole-archive ${_plugin} -Wl,--no-whole-archive)
    endforeach()
    target_link_libraries(maitetsu_switch PRIVATE engine_api)
elseif(NOT KRKR_SWITCH_SHELL_TEST)
    message(WARNING
        "engine_api target is not defined yet. Linking/booting the full game "
        "requires the KRKR_SWITCH engine dependency profile and EGL backend "
        "to be wired into the root build. Use KRKR_SWITCH_SHELL_TEST=ON for "
        "the first native-shell device test.")
endif()

target_link_libraries(maitetsu_switch PRIVATE
    SDL2::SDL2
    EGL
    GLESv2
    glapi
    drm_nouveau
    nx
    m
)

# devkitPro's Switch.cmake provides these helpers when configured with the
# Switch toolchain. Guard them so host-side syntax/CMake checks do not fail.
if(COMMAND nx_generate_nacp AND COMMAND nx_create_nro)
    if(KRKR_SWITCH_SHELL_TEST)
        set(MAITETSU_SWITCH_NAME "Maitetsu Switch Shell Test")
        set(MAITETSU_SWITCH_VERSION "0.1.0-shelltest")
    else()
        set(MAITETSU_SWITCH_NAME "Maitetsu")
        file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../../VERSION" MAITETSU_SWITCH_VERSION LIMIT_COUNT 1)
    endif()
    nx_generate_nacp(maitetsu_switch.nacp
        NAME "${MAITETSU_SWITCH_NAME}"
        AUTHOR "Seikowo Team"
        VERSION "${MAITETSU_SWITCH_VERSION}"
    )
    nx_create_nro(maitetsu_switch
        NACP maitetsu_switch.nacp
        ICON ${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg
        # ROMFS ${CMAKE_CURRENT_SOURCE_DIR}/romfs
    )
endif()
