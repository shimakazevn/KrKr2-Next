# Nintendo Switch dependency profile.
#
# The engine's module CMakeLists were written against vcpkg package names.
# On Switch there is no vcpkg: heavy libraries come from devkitPro portlibs,
# a few small header/source libraries are fetched pinned below, and the
# remaining vcpkg-only names are satisfied by the small config packages in
# platforms/switch/cmake-packages (targets are defined here, once).
#
# This file is included from the root CMakeLists after project() and before
# any engine subdirectory, only when KRKR_SWITCH=ON.

if(NOT DEFINED ENV{DEVKITPRO})
    message(FATAL_ERROR "KRKR_SWITCH needs DEVKITPRO set (devkitPro toolchain)")
endif()
set(KRKR_SWITCH_DKP "$ENV{DEVKITPRO}")
set(KRKR_SWITCH_PORTLIBS "${KRKR_SWITCH_DKP}/portlibs/switch")
set(KRKR_SWITCH_LIBNX "${KRKR_SWITCH_DKP}/libnx")
set(KRKR_SWITCH_COMPAT "${CMAKE_SOURCE_DIR}/platforms/switch/compat")

list(PREPEND CMAKE_PREFIX_PATH
    "${CMAKE_SOURCE_DIR}/platforms/switch/cmake-packages"
    "${KRKR_SWITCH_PORTLIBS}"
)
list(PREPEND CMAKE_MODULE_PATH
    "${CMAKE_SOURCE_DIR}/platforms/switch/cmake-modules"
)
list(APPEND CMAKE_FIND_ROOT_PATH
    "${KRKR_SWITCH_PORTLIBS}"
    "${KRKR_SWITCH_LIBNX}"
)

include_directories(
    "${KRKR_SWITCH_COMPAT}/include"
    "${KRKR_SWITCH_PORTLIBS}/include"
    "${KRKR_SWITCH_PORTLIBS}/include/freetype2"
    "${KRKR_SWITCH_LIBNX}/include"
)
link_directories(
    "${KRKR_SWITCH_PORTLIBS}/lib"
    "${KRKR_SWITCH_LIBNX}/lib"
)

# --- fetched pinned small libraries -------------------------------------
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

FetchContent_Declare(krkr_fmt
    URL https://github.com/fmtlib/fmt/archive/refs/tags/11.2.0.tar.gz
)
FetchContent_Declare(krkr_spdlog
    URL https://github.com/gabime/spdlog/archive/refs/tags/v1.15.3.tar.gz
)
FetchContent_Declare(krkr_uchardet
    URL https://gitlab.freedesktop.org/uchardet/uchardet/-/archive/v0.0.8/uchardet-v0.0.8.tar.gz
)
FetchContent_Declare(krkr_highway
    URL https://github.com/google/highway/archive/refs/tags/1.2.0.tar.gz
)
FetchContent_Populate(krkr_fmt)
FetchContent_Populate(krkr_spdlog)
FetchContent_Populate(krkr_uchardet)

# Highway has a real CMake build; use it with tests/examples/contrib off.
set(HWY_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_CONTRIB OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(krkr_highway)
if(TARGET hwy AND NOT TARGET hwy::hwy)
    add_library(hwy::hwy ALIAS hwy)
endif()

# --- helper --------------------------------------------------------------
function(krkr_switch_imported target lib)
    if(NOT TARGET ${target})
        add_library(${target} STATIC IMPORTED GLOBAL)
        set_target_properties(${target} PROPERTIES
            IMPORTED_LOCATION "${KRKR_SWITCH_PORTLIBS}/lib/lib${lib}.a"
            INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_PORTLIBS}/include"
        )
    endif()
endfunction()

function(krkr_switch_interface target)
    if(NOT TARGET ${target})
        add_library(${target} INTERFACE IMPORTED GLOBAL)
        set_target_properties(${target} PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_COMPAT}/include;${KRKR_SWITCH_PORTLIBS}/include"
        )
    endif()
endfunction()

# fmt / spdlog header-only
if(NOT TARGET fmt::fmt)
    add_library(fmt::fmt INTERFACE IMPORTED GLOBAL)
    set_target_properties(fmt::fmt PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${krkr_fmt_SOURCE_DIR}/include"
        INTERFACE_COMPILE_DEFINITIONS "FMT_HEADER_ONLY=1"
    )
endif()
if(NOT TARGET spdlog::spdlog)
    add_library(spdlog::spdlog INTERFACE IMPORTED GLOBAL)
    set_target_properties(spdlog::spdlog PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${krkr_spdlog_SOURCE_DIR}/include"
        INTERFACE_COMPILE_DEFINITIONS "SPDLOG_HEADER_ONLY=1;SPDLOG_FMT_EXTERNAL=1"
        INTERFACE_LINK_LIBRARIES "fmt::fmt"
    )
endif()

# uchardet from source (small C++ library, MPL-1.1/GPL/LGPL tri-license)
if(NOT TARGET uchardet::libuchardet)
    file(GLOB KRKR_UCHARDET_SOURCES
        "${krkr_uchardet_SOURCE_DIR}/src/*.cpp"
        "${krkr_uchardet_SOURCE_DIR}/src/LangModels/*.cpp"
    )
    add_library(krkr_uchardet_static STATIC ${KRKR_UCHARDET_SOURCES})
    target_include_directories(krkr_uchardet_static PUBLIC
        "${krkr_uchardet_SOURCE_DIR}/src"
    )
    add_library(uchardet::libuchardet ALIAS krkr_uchardet_static)
endif()

# --- portlibs imported targets ------------------------------------------
krkr_switch_imported(LibArchive::LibArchive archive)
krkr_switch_imported(LibXml2::LibXml2 xml2)
set_target_properties(LibXml2::LibXml2 PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_PORTLIBS}/include/libxml2;${KRKR_SWITCH_PORTLIBS}/include"
    INTERFACE_LINK_LIBRARIES "z;m"
)
krkr_switch_imported(unofficial::minizip::minizip minizip)
krkr_switch_imported(tinyxml2::tinyxml2 tinyxml2)
krkr_switch_imported(Vorbis::vorbis vorbis)
krkr_switch_imported(Vorbis::vorbisfile vorbisfile)
krkr_switch_imported(Vorbis::vorbisenc vorbisenc)
krkr_switch_imported(krkr_switch_ogg ogg)
# static libraries: what each of them needs comes after it
set_property(TARGET Vorbis::vorbis PROPERTY INTERFACE_LINK_LIBRARIES "krkr_switch_ogg;m")
set_property(TARGET Vorbis::vorbisfile PROPERTY INTERFACE_LINK_LIBRARIES "Vorbis::vorbis;krkr_switch_ogg")
set_property(TARGET Vorbis::vorbisenc PROPERTY INTERFACE_LINK_LIBRARIES "Vorbis::vorbis")
krkr_switch_imported(Opus::opus opus)
set_target_properties(Opus::opus PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_PORTLIBS}/include/opus;${KRKR_SWITCH_PORTLIBS}/include"
)
krkr_switch_imported(OpusFile::opusfile opusfile)
set_target_properties(OpusFile::opusfile PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_PORTLIBS}/include/opus;${KRKR_SWITCH_PORTLIBS}/include"
    INTERFACE_LINK_LIBRARIES "Opus::opus;krkr_switch_ogg"
)
krkr_switch_imported(oniguruma::onig onig)
krkr_switch_imported(WebP::webp webp)
krkr_switch_imported(WebP::webpdecoder webp)
krkr_switch_imported(WebP::webpdemux webpdemux)
krkr_switch_imported(avif avif)
krkr_switch_imported(lz4::lz4 lz4)
krkr_switch_imported(krkr_switch_dav1d dav1d)

# FFmpeg variables used by movie/sound/libbpg CMakeLists
set(FFMPEG_INCLUDE_DIRS "${KRKR_SWITCH_PORTLIBS}/include")
set(FFMPEG_LIBRARIES
    "${KRKR_SWITCH_PORTLIBS}/lib/libavfilter.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libavformat.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libavcodec.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libswscale.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libswresample.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libpostproc.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libavutil.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libdav1d.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libass.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libharfbuzz.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libfribidi.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libfreetype.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libbz2.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libpng16.a"
    "${KRKR_SWITCH_PORTLIBS}/lib/libz.a"
    m
)
set(DAV1D_INCLUDE_DIR "${KRKR_SWITCH_PORTLIBS}/include")
set(DAV1D_LIBRARY "${KRKR_SWITCH_PORTLIBS}/lib/libdav1d.a")

# --- compat / stub targets ------------------------------------------------
# Boost subset, OpenCV subset and libgdiplus are provided by compat headers
# and stub sources under platforms/switch/compat. See DEPENDENCIES.md.
krkr_switch_interface(Boost::locale)
krkr_switch_interface(Boost::phoenix)
krkr_switch_interface(Boost::spirit)
krkr_switch_interface(Boost::iostreams)
krkr_switch_interface(opencv_core)
krkr_switch_interface(opencv_imgproc)

if(NOT TARGET krkr_switch_stubs)
    add_library(krkr_switch_stubs STATIC
        "${KRKR_SWITCH_COMPAT}/src/switch_stubs.cpp"
    )
    target_include_directories(krkr_switch_stubs PUBLIC
        "${KRKR_SWITCH_COMPAT}/include"
        "${KRKR_SWITCH_PORTLIBS}/include"
    )
endif()
foreach(_stub_target unrar::unrar 7zip::7zip libgdiplus::libgdiplus)
    if(NOT TARGET ${_stub_target})
        add_library(${_stub_target} INTERFACE IMPORTED GLOBAL)
        set_target_properties(${_stub_target} PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${KRKR_SWITCH_COMPAT}/include;${KRKR_SWITCH_PORTLIBS}/include"
            INTERFACE_LINK_LIBRARIES "krkr_switch_stubs"
        )
    endif()
endforeach()

# JXR is stubbed at the loader level; variables only satisfy find_package.
set(JXR_INCLUDE_DIRS "${KRKR_SWITCH_COMPAT}/include")
set(JXR_LIBRARIES krkr_switch_stubs)

add_compile_definitions(
    TVP_NO_7ZIP=1
    KRKR_SWITCH_NO_UNRAR=1
    KRKR_SWITCH_NO_JXR=1
)

message(STATUS "Switch deps: portlibs=${KRKR_SWITCH_PORTLIBS}")
