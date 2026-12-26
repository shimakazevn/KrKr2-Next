cmake_minimum_required(VERSION 3.19)
project(layerExDraw LANGUAGES CXX C)

add_library(${PROJECT_NAME} STATIC)
target_link_libraries(${PROJECT_NAME} PRIVATE krkr2plugin)

if(KRKR_SWITCH)
    target_sources(${PROJECT_NAME} PRIVATE
            ${CMAKE_SOURCE_DIR}/platforms/switch/compat/src/layerex_draw_stub.cpp
    )
elseif(WINDOWS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE -DUNICODE -D_UNICODE)
    target_sources(${PROJECT_NAME} PRIVATE
            windows/main.cpp
            windows/LayerExDraw.cpp
    )
else()
    target_sources(${PROJECT_NAME} PRIVATE
            general/main.cpp
            general/LayerExDraw.cpp
            general/DrawPath.cpp
    )

    # Workaround for vcpkg libgdiplus missing include directory
    if(DEFINED VCPKG_TARGET_TRIPLET)
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    if(DEFINED ENV{VCPKG_ROOT} AND DEFINED VCPKG_TARGET_TRIPLET)
        file(MAKE_DIRECTORY "$ENV{VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    if(DEFINED _VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        file(MAKE_DIRECTORY "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    if(DEFINED VCPKG_INSTALLED_DIR)
        file(MAKE_DIRECTORY "${VCPKG_INSTALLED_DIR}/include")
    endif()
    find_package(libgdiplus CONFIG REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE libgdiplus::libgdiplus)

    set(VCPKG_INSTALL_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}")

    # glibconfig
    # https://invent.kde.org/frameworks/extra-cmake-modules/-/blob/master/find-modules/FindGLIB2.cmake
    target_include_directories(${PROJECT_NAME} PUBLIC "${VCPKG_INSTALL_DIR}/lib/glib-2.0/include")
    target_include_directories(${PROJECT_NAME} PUBLIC "${VCPKG_INSTALL_DIR}/include/glib-2.0")

endif ()
