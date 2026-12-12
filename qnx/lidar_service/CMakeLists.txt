cmake_minimum_required(VERSION 3.16)
project(lidar_service C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/uld
    ${CMAKE_CURRENT_SOURCE_DIR}/../../common
)

set(LIDAR_SOURCES
    lidar_main.c
    vl53l5cx_driver.cpp
    uld/platform.cpp
    uld/vl53l5cx_api.cpp
)

add_executable(lidar_service ${LIDAR_SOURCES})

if(QNX)
    target_link_libraries(lidar_service PRIVATE m)
elseif(WIN32)
    target_link_libraries(lidar_service PRIVATE ws2_32)
else()
    target_link_libraries(lidar_service PRIVATE pthread m)
endif()
