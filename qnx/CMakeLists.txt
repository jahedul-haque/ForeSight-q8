cmake_minimum_required(VERSION 3.16)
project(foresight_q8 C)

option(FORESIGHT_PREVIEW_ONLY "Build just the cockpit renderer" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    set(QNX TRUE)
    add_compile_definitions(_QNX_SOURCE)
    add_compile_options(-O2)
endif()

add_subdirectory(cluster_ui)
if(NOT FORESIGHT_PREVIEW_ONLY)
    add_subdirectory(lidar_service)
    add_subdirectory(veh_resmgr)
    add_subdirectory(mp3_service)
    add_subdirectory(ai_copilot)
endif()
