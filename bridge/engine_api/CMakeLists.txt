cmake_minimum_required(VERSION 3.16)

project(engine_api LANGUAGES C CXX)

if(IOS OR KRKR_SWITCH)
    add_library(engine_api STATIC
        src/engine_api.cpp
    )
elseif(ANDROID)
    # On Android, include the JNI entry point (JNI_OnLoad, Surface bridge)
    # directly in engine_api.so so that System.loadLibrary("engine_api")
    # triggers JNI_OnLoad and registers JNI native methods.
    add_library(engine_api SHARED
        src/engine_api.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../platforms/android/cpp/krkr2_android.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../platforms/android/cpp/game_host_jni.cpp
    )
else()
    add_library(engine_api SHARED
        src/engine_api.cpp
    )
endif()

target_compile_features(engine_api PRIVATE cxx_std_17)

if(IOS OR KRKR_SWITCH)
    # iOS static library: ensure symbols are visible so Dart FFI
    # DynamicLibrary.process() can find them when linked into Runner
    target_compile_definitions(engine_api PRIVATE ENGINE_API_EXPORT_SYMBOLS)
else()
    target_compile_definitions(engine_api PRIVATE ENGINE_API_BUILD_SHARED)
endif()
target_include_directories(engine_api
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(TARGET krkr2core AND TARGET krkr2plugin)
    target_compile_definitions(engine_api PRIVATE ENGINE_API_USE_KRKR2_RUNTIME)
    target_link_libraries(engine_api PRIVATE monocypher) # environ/PatchCrypto.h

    # Plugins that are libraries of their own, by the name of the target, not of the folder. A name that is no target would leave the
    # plugin out without a word, and Plugins.link() does not complain either: layerExDraw was missing in this way.
    # Not here on purpose: json (its functions only pretend), steam and DrawDeviceForSteam (nothing behind them on a phone).
    set(KRKR2_PLUGIN_TARGETS psbfile psdfile layerExDraw motionplayer kagparserex fstat)
    foreach(_PLUGIN_TARGET ${KRKR2_PLUGIN_TARGETS})
        if(NOT TARGET ${_PLUGIN_TARGET})
            message(FATAL_ERROR "engine_api: there is no target '${_PLUGIN_TARGET}' for a plugin")
        endif()
    endforeach()
    
    if(KRKR_SWITCH)
        # A static library: the program that links it names the plugins as a whole, see platforms/switch/CMakeLists.txt.
        target_link_libraries(engine_api PRIVATE krkr2core krkr2plugin ${KRKR2_PLUGIN_TARGETS})
        set_property(GLOBAL PROPERTY KRKR2_PLUGIN_TARGETS krkr2plugin ${KRKR2_PLUGIN_TARGETS})
    elseif(ANDROID OR (UNIX AND NOT APPLE))
        # The linker strips unreferenced objects from static libraries.
        # Since plugins register themselves via static initializers, they appear unreferenced. tests/check_plugins.py looks whether they are there.
        # We must use --whole-archive to force the linker to include all plugin objects.
        target_link_libraries(engine_api PRIVATE krkr2core -Wl,--whole-archive krkr2plugin -Wl,--no-whole-archive)
        foreach(_PLUGIN_TARGET ${KRKR2_PLUGIN_TARGETS})
            if(TARGET ${_PLUGIN_TARGET})
                target_link_libraries(engine_api PRIVATE -Wl,--whole-archive ${_PLUGIN_TARGET} -Wl,--no-whole-archive)
            endif()
        endforeach()
    elseif(APPLE)
        target_link_libraries(engine_api PRIVATE krkr2core krkr2plugin)
        target_link_options(engine_api PRIVATE "LINKER:-force_load,$<TARGET_FILE:krkr2plugin>")
        foreach(_PLUGIN_TARGET ${KRKR2_PLUGIN_TARGETS})
            if(TARGET ${_PLUGIN_TARGET})
                target_link_libraries(engine_api PRIVATE ${_PLUGIN_TARGET})
                target_link_options(engine_api PRIVATE "LINKER:-force_load,$<TARGET_FILE:${_PLUGIN_TARGET}>")
            endif()
        endforeach()
    else()
        target_link_libraries(engine_api PRIVATE krkr2core krkr2plugin)
        foreach(_PLUGIN_TARGET ${KRKR2_PLUGIN_TARGETS})
            if(TARGET ${_PLUGIN_TARGET})
                target_link_libraries(engine_api PRIVATE ${_PLUGIN_TARGET})
            endif()
        endforeach()
    endif()
endif()

# On Apple platforms, ANGLE GL symbols conflict with system OpenGL.framework.
# Use -force_load to ensure ANGLE's libGLESv2 and libEGL are fully linked
# so their GL/EGL functions take priority over system equivalents.
if(APPLE AND NOT ANDROID)
    find_package(unofficial-angle CONFIG QUIET)
    if(unofficial-angle_FOUND)
        # Get the actual .a file paths from the imported targets
        get_target_property(_ANGLE_GLES_LOC unofficial::angle::libGLESv2 IMPORTED_LOCATION_DEBUG)
        if(NOT _ANGLE_GLES_LOC)
            get_target_property(_ANGLE_GLES_LOC unofficial::angle::libGLESv2 IMPORTED_LOCATION_RELEASE)
        endif()
        get_target_property(_ANGLE_EGL_LOC unofficial::angle::libEGL IMPORTED_LOCATION_DEBUG)
        if(NOT _ANGLE_EGL_LOC)
            get_target_property(_ANGLE_EGL_LOC unofficial::angle::libEGL IMPORTED_LOCATION_RELEASE)
        endif()
        get_target_property(_ANGLE_LIB_LOC unofficial::angle::libANGLE IMPORTED_LOCATION_DEBUG)
        if(NOT _ANGLE_LIB_LOC)
            get_target_property(_ANGLE_LIB_LOC unofficial::angle::libANGLE IMPORTED_LOCATION_RELEASE)
        endif()

        if(_ANGLE_GLES_LOC)
            target_link_options(engine_api PRIVATE
                "LINKER:-force_load,${_ANGLE_GLES_LOC}"
            )
            message(STATUS "engine_api: force_load ANGLE libGLESv2: ${_ANGLE_GLES_LOC}")
        endif()
        if(_ANGLE_EGL_LOC)
            target_link_options(engine_api PRIVATE
                "LINKER:-force_load,${_ANGLE_EGL_LOC}"
            )
            message(STATUS "engine_api: force_load ANGLE libEGL: ${_ANGLE_EGL_LOC}")
        endif()
        if(_ANGLE_LIB_LOC)
            target_link_options(engine_api PRIVATE
                "LINKER:-force_load,${_ANGLE_LIB_LOC}"
            )
            message(STATUS "engine_api: force_load ANGLE libANGLE: ${_ANGLE_LIB_LOC}")
        endif()
    endif()
endif()

set_target_properties(engine_api PROPERTIES
    OUTPUT_NAME "engine_api"
)

# A shared library links on Linux although functions are missing, and only fails when it is opened.
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT KRKR_SWITCH)
    target_link_options(engine_api PRIVATE -Wl,--no-undefined)
endif()
if(UNIX AND NOT ANDROID AND NOT IOS AND NOT KRKR_SWITCH)
    # All that is not of the system is linked in: no folder of the computer it is built on is of use to anybody.
    set_target_properties(engine_api PROPERTIES SKIP_BUILD_RPATH ON)
endif()

# On Android, link Android system EGL/GLES3 and system libs
if(ANDROID)
    target_link_libraries(engine_api PRIVATE EGL GLESv3 log android)
    message(STATUS "engine_api: Android using system EGL/GLES3")
endif()
if(KRKR_SWITCH)
    target_link_libraries(engine_api PRIVATE EGL GLESv2 glapi drm_nouveau nx)
    message(STATUS "engine_api: Switch using Mesa EGL/GLESv2")
endif()

if("$ENV{KRKR_COUNT_ALLOCATIONS}")
    target_compile_definitions(engine_api PRIVATE KRKR_COUNT_ALLOCATIONS)
endif()
