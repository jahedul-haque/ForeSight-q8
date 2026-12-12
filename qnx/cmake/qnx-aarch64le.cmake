# QNX SDP 8.0 CMake Toolchain File for Raspberry Pi 4 (aarch64le)

set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# Ensure QNX environment variables are defined
if(NOT DEFINED ENV{QNX_HOST} OR NOT DEFINED ENV{QNX_TARGET})
    message(FATAL_ERROR "QNX_HOST and QNX_TARGET environment variables must be defined. Run 'source qnxsdp-env.sh' first.")
endif()

set(QNX_HOST $ENV{QNX_HOST})
set(QNX_TARGET $ENV{QNX_TARGET})

# QNX cross-compilers
if(CMAKE_HOST_WIN32)
    set(QNX_TOOL_SUFFIX ".exe")
endif()
set(CMAKE_C_COMPILER ${QNX_HOST}/usr/bin/qcc${QNX_TOOL_SUFFIX})
set(CMAKE_C_COMPILER_ARG1 "-Vgcc_ntoaarch64le")
set(CMAKE_CXX_COMPILER ${QNX_HOST}/usr/bin/q++${QNX_TOOL_SUFFIX})
set(CMAKE_CXX_COMPILER_ARG1 "-Vgcc_ntoaarch64le")

set(CMAKE_AR ${QNX_HOST}/usr/bin/ntoaarch64-ar${QNX_TOOL_SUFFIX} CACHE PATH "archiver")
set(CMAKE_RANLIB ${QNX_HOST}/usr/bin/ntoaarch64-ranlib${QNX_TOOL_SUFFIX} CACHE PATH "ranlib")

# Target Sysroot & Search paths
set(CMAKE_FIND_ROOT_PATH ${QNX_TARGET})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Optimization & Architecture Flags for Cortex-A72 (RPi4)
set(QNX_ARCH_FLAGS "-march=armv8-a+crc -mtune=cortex-a72 -O3 -fstack-protector-strong")
set(CMAKE_C_FLAGS_INIT "${QNX_ARCH_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${QNX_ARCH_FLAGS}")
