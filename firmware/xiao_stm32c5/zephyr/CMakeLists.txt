cmake_minimum_required(VERSION 3.13.1)
include($ENV{ZEPHYR_BASE}/cmake/app/boilerplate.cmake NO_POLICY_SCOPE)
project(xiao_stm32c5_qnx_bridge)

target_include_directories(app PRIVATE ../include)
FILE(GLOB app_sources ../src/*.c*)
target_sources(app PRIVATE ${app_sources})
