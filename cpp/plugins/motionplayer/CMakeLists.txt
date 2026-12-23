cmake_minimum_required(VERSION 3.19)
project(motionplayer)

add_library(${PROJECT_NAME} STATIC)

target_sources(${PROJECT_NAME} PRIVATE
    main.cpp
    EmotePlayer.cpp
    Player.cpp
    ResourceManager.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE krkr2plugin)

# arm64 (phones, iOS) can multiply and add in one step with one rounding. The original rounds twice, and where a
# number is cut to a whole one afterwards, an opacity for example, that makes it another number.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE -ffp-contract=off)
endif()
