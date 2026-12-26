cmake_minimum_required(VERSION 3.19)
project(psdfile)

add_library(${PROJECT_NAME} STATIC)

if(KRKR_SWITCH)
    target_sources(${PROJECT_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/platforms/switch/compat/src/psdfile_stub.cpp
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE krkr2plugin)
else()
    add_subdirectory(psdparse)
    target_sources(${PROJECT_NAME} PRIVATE
        main.cpp
        psdclass.cpp
        psdclass_loadmem.cpp
        psdclass_loadstream.cpp
        psdclass_loadstreambase.cpp
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE krkr2plugin psdparse)
endif()
