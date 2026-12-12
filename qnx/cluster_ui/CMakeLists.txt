cmake_minimum_required(VERSION 3.16)
project(cluster_ui C)

set(CMAKE_C_STANDARD 11)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../common
    ${CMAKE_CURRENT_SOURCE_DIR}/../veh_resmgr
)

set(CLUSTER_SOURCES
    cluster_main.c
    snapshot.c
    render_gauges.c
    render_hud.c
    infotainment_panel.c
    ai_panel.c
    spi_display.c
    ../veh_resmgr/shm_manager.c
)

add_executable(cluster_ui ${CLUSTER_SOURCES})

if(QNX)
    find_library(SCREEN_LIB screen HINTS "$ENV{QNX_TARGET}/aarch64le/usr/lib" REQUIRED)
    target_compile_definitions(cluster_ui PRIVATE USE_QNX_SCREEN)
    target_link_libraries(cluster_ui PRIVATE ${SCREEN_LIB} m)
elseif(WIN32)
    target_link_libraries(cluster_ui PRIVATE ws2_32 m)
else()
    target_link_libraries(cluster_ui PRIVATE pthread m)
endif()
