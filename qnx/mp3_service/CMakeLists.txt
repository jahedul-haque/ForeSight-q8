cmake_minimum_required(VERSION 3.16)
project(mp3_service C)

set(CMAKE_C_STANDARD 11)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../common
)
add_executable(mp3_service mp3_main.c)
find_path(SDL2_INCLUDE_DIR NAMES SDL2/SDL.h)
find_library(SDL2_LIB SDL2)
if(SDL2_INCLUDE_DIR AND SDL2_LIB)
    target_compile_definitions(mp3_service PRIVATE USE_SDL2_AUDIO)
    target_include_directories(mp3_service PRIVATE ${SDL2_INCLUDE_DIR})
    target_link_libraries(mp3_service PRIVATE ${SDL2_LIB})
endif()
if(WIN32)
    target_link_libraries(mp3_service PRIVATE ws2_32)
elseif(NOT QNX)
    target_link_libraries(mp3_service PRIVATE pthread)
endif()
target_link_libraries(mp3_service PRIVATE m)
