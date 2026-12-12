cmake_minimum_required(VERSION 3.16)
project(veh_resmgr C)

set(CMAKE_C_STANDARD 11)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../common
)

set(RESMGR_SOURCES
    resmgr_main.c
    serial_reader.c
    shm_manager.c
)

add_executable(veh_resmgr ${RESMGR_SOURCES})

if(QNX)
    target_link_libraries(veh_resmgr PRIVATE m)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(veh_resmgr PRIVATE pthread rt m)
else()
    # Windows / other host
endif()
