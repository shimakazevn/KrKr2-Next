cmake_minimum_required(VERSION 3.28)

find_program(CCACHE_PROGRAM ccache)

if (CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    message(STATUS "Ccache found: ${CCACHE_PROGRAM}")
endif ()

add_compile_definitions(
        $<$<CONFIG:Debug>:DEBUG>
        $<$<CONFIG:Debug>:_DEBUG>   # 对于 MSVC 兼容性
        $<$<NOT:$<CONFIG:Debug>>:NDEBUG>
)

# The build type of the engine, whatever Gradle asks for: a debug APK for tests with
# the engine of a release (see build.gradle.kts of apps/flutter_app).
if(KRKR_NATIVE_TYPE)
    set(CMAKE_BUILD_TYPE "${KRKR_NATIVE_TYPE}" CACHE STRING "" FORCE)
endif()

option(KRKR_SWITCH "build for Nintendo Switch homebrew (devkitPro/libnx)" OFF)
if(KRKR_SWITCH)
    set(SWITCH ON)
    if(NOT CMAKE_SYSTEM_NAME)
        set(CMAKE_SYSTEM_NAME NintendoSwitch)
    endif()
endif()

# Detect Android build: Gradle may set CMAKE_SYSTEM_NAME=Android or VCPKG_TARGET_ANDROID=ON
# before project() is called; the ANDROID variable is only set after project().
if(KRKR_SWITCH)
    # devkitPro toolchain is supplied by the caller; Switch dependencies come
    # from portlibs + cmake/switch_deps.cmake, never from vcpkg.
    message(STATUS "Switch homebrew build: devkitPro toolchain, portlibs profile")
elseif(VCPKG_TARGET_ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(VCPKG_TARGET_ANDROID ON)
    # Gradle passes ANDROID_NDK as a CMake -D variable, propagate it to env
    if(DEFINED ANDROID_NDK AND NOT DEFINED ENV{ANDROID_NDK_HOME})
        set(ENV{ANDROID_NDK_HOME} "${ANDROID_NDK}")
    elseif(DEFINED CMAKE_ANDROID_NDK AND NOT DEFINED ENV{ANDROID_NDK_HOME})
        set(ENV{ANDROID_NDK_HOME} "${CMAKE_ANDROID_NDK}")
    elseif(DEFINED ENV{ANDROID_NDK})
        set(ENV{ANDROID_NDK_HOME} "$ENV{ANDROID_NDK}")
    endif()
    # If Gradle already set CMAKE_TOOLCHAIN_FILE to vcpkg and VCPKG_CHAINLOAD_TOOLCHAIN_FILE
    # to the Android NDK toolchain, we only need to set VCPKG_TARGET_TRIPLET here.
    # Otherwise, fall back to the vcpkg_android.cmake helper.
    if(DEFINED VCPKG_CHAINLOAD_TOOLCHAIN_FILE)
        # Gradle already configured the toolchain chain; just set the triplet
        if(DEFINED VCPKG_ROOT AND NOT DEFINED ENV{VCPKG_ROOT})
            set(ENV{VCPKG_ROOT} "${VCPKG_ROOT}")
        endif()
        if(ANDROID_ABI MATCHES "arm64-v8a")
            set(VCPKG_TARGET_TRIPLET "arm64-android" CACHE STRING "" FORCE)
        elseif(ANDROID_ABI MATCHES "armeabi-v7a")
            set(VCPKG_TARGET_TRIPLET "arm-android" CACHE STRING "" FORCE)
        elseif(ANDROID_ABI MATCHES "x86_64")
            set(VCPKG_TARGET_TRIPLET "x64-android" CACHE STRING "" FORCE)
        elseif(ANDROID_ABI MATCHES "x86")
            set(VCPKG_TARGET_TRIPLET "x86-android" CACHE STRING "" FORCE)
        endif()
        message(STATUS "Android build with Gradle-managed toolchain: triplet=${VCPKG_TARGET_TRIPLET}")
    else()
        include(cmake/vcpkg_android.cmake)
    endif()
else()
    set(CMAKE_TOOLCHAIN_FILE $ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake)
endif()

set(APP_NAME krkr2)

# On CI, show every library that fails in one run instead of only the first.
if(DEFINED ENV{CI})
    list(APPEND VCPKG_INSTALL_OPTIONS "--keep-going")
endif()

project(${APP_NAME})

if(KRKR_SWITCH)
    set(SWITCH ON)
    add_compile_definitions(KRKR_SWITCH=1)
    add_compile_options(-Wno-inconsistent-missing-override -fno-delete-null-pointer-checks)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/switch_deps.cmake)
endif()

if(ANDROID)
    add_compile_options(-Wno-inconsistent-missing-override)
endif()

if(KRKR_SWITCH)
    option(ENABLE_TESTS "enable tests execute build(exclude android)" OFF)
    option(BUILD_TOOLS "build tools execute build(exclude android ios)" OFF)
else()
    option(ENABLE_TESTS "enable tests execute build(exclude android)" ON)
    option(BUILD_TOOLS "build tools execute build(exclude android ios)" ON)
endif()
option(BUILD_ENGINE_API "build engine_api bridge shared library" ON)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The engine is many static libraries that call each other through tiny functions.
# Setting the property on the wrapper targets only (see the end of this file) does not
# reach them, so make it the default before any of them is created.
# Off: with it, also for cpp/core/tjs2 alone, the engine stops at startup with a
# length_error ("vector"). The cause is not known yet.
option(MAITETSU_TEST_KEYS "take patches signed with the key for tests, whose private half is public (PatchConfig.h)" OFF)
if(MAITETSU_TEST_KEYS)
    add_compile_definitions(MAITETSU_TEST_KEYS)
endif()
option(KRKR_FULL_LTO "optimise the whole engine at link time" OFF)
if(KRKR_FULL_LTO AND (ANDROID OR IOS) AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    # Parts of the engine call methods on null objects and test |this|. With whole-program
    # optimisation the callers have to be compiled with the same rule as tjs2.
    add_compile_options(-fno-delete-null-pointer-checks)
endif()
if(ANDROID)
    # Direct calls inside the library instead of going through the PLT.
    add_link_options(-Wl,-Bsymbolic-functions)
endif()

set(KRKR2CORE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core)
set(KRKR2PLUGIN_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/plugins)

if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/EHsc>" "/MP" "/utf-8")
    add_link_options("/ignore:4099" "/INCREMENTAL" "/DEBUG:FASTLINK")
    # set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(ANDROID)
    if(BUILD_ENGINE_API)
        # When BUILD_ENGINE_API is ON (Flutter build), krkr2_android.cpp is compiled
        # directly into libengine_api.so, so we don't need a separate libkrkr2.so.
        # Just skip building the standalone krkr2 target.
    else()
        add_library(${PROJECT_NAME} SHARED ${CMAKE_CURRENT_SOURCE_DIR}/platforms/android/cpp/krkr2_android.cpp)
        find_package(unofficial-breakpad CONFIG REQUIRED)
        target_link_libraries(${PROJECT_NAME} PUBLIC unofficial::breakpad::libbreakpad_client)
    endif()
elseif(LINUX)
    add_executable(${PROJECT_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/platforms/linux/main.cpp)
elseif(WINDOWS)
    add_executable(${PROJECT_NAME}
        ${CMAKE_CURRENT_SOURCE_DIR}/platforms/windows/main.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/platforms/windows/game.rc
    )
elseif(IOS)
    # iOS uses Flutter as the app shell; only build engine libraries.
    # engine_api is built as a static library and linked into the Flutter Runner.
elseif(MACOS)
    # macOS uses Flutter as the app shell; only build engine libraries.
    # The standalone krkr2 executable (cocos2dx) is no longer produced.
elseif(KRKR_SWITCH)
    # Switch uses platforms/switch as the native shell; added after engine_api.
endif()

# external lib
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/cpp/external)

# build library
add_subdirectory(${KRKR2CORE_PATH})
add_subdirectory(${KRKR2PLUGIN_PATH})
if(BUILD_ENGINE_API)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/bridge/engine_api)
endif()
if(KRKR_SWITCH)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/platforms/switch)
endif()

# Link the standalone executable target (not needed on macOS where Flutter is the app shell)
if(TARGET ${PROJECT_NAME})
    target_link_libraries(${PROJECT_NAME} PUBLIC
        krkr2plugin krkr2core
    )

    ## app config
    if(APPLE)
        set_target_properties(${APP_NAME} PROPERTIES RESOURCE "${APP_UI_RES}")
        if(MACOSX)
            set_target_properties(${APP_NAME} PROPERTIES
                    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/platforms/apple/macos/Info.plist"
            )
        endif()
    endif()
endif()

if(ENABLE_TESTS AND NOT (IOS OR ANDROID OR KRKR_SWITCH))
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        add_subdirectory(tests)
    endif()
endif()

if(BUILD_TOOLS AND NOT (IOS OR ANDROID OR KRKR_SWITCH))
    add_subdirectory(tools)
endif()

# Enable Link Time Optimization (LTO) / Interprocedural Optimization (IPO)
# This significantly boosts C++ engine performance on mobile devices.
if(KRKR_SWITCH)
    set(ipo_supported FALSE)
else()
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
endif()
if(ipo_supported)
    message(STATUS "IPO / LTO enabled for engine core libraries.")
    if(TARGET krkr2core)
        set_property(TARGET krkr2core PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    if(TARGET krkr2plugin)
        set_property(TARGET krkr2plugin PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    if(TARGET ${PROJECT_NAME})
        set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    if(TARGET engine_api)
        set_property(TARGET engine_api PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
else()
    message(STATUS "IPO / LTO not supported: ${ipo_error}")
endif()
