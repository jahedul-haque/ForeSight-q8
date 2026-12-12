cmake_minimum_required(VERSION 3.16)
project(ai_copilot C)

set(CMAKE_C_STANDARD 11)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../common
    ${CMAKE_CURRENT_SOURCE_DIR}/../veh_resmgr
)

set(AI_SOURCES
    copilot_main.c
    prompt_builder.c
    maintenance.c
    llm_runner.c
    ../veh_resmgr/shm_manager.c
)

add_executable(ai_copilot ${AI_SOURCES})

target_link_libraries(ai_copilot PRIVATE m)
if(WIN32)
    target_link_libraries(ai_copilot PRIVATE ws2_32)
elseif(NOT QNX)
    target_link_libraries(ai_copilot PRIVATE pthread)
endif()

option(FORESIGHT_ENABLE_GGUF "Run local GGUF models through llama.cpp" OFF)
if(FORESIGHT_ENABLE_GGUF)
    find_path(FORESIGHT_LLAMA_INCLUDE_DIR llama.h PATH_SUFFIXES llama.cpp REQUIRED)
    find_library(FORESIGHT_LLAMA_LIB llama
        HINTS "${CMAKE_CURRENT_SOURCE_DIR}/../../llama-runtime" /usr/lib/llama.cpp REQUIRED)
    get_filename_component(llama_library_dir "${FORESIGHT_LLAMA_LIB}" DIRECTORY)
    find_library(FORESIGHT_GGML_LIB ggml HINTS "${llama_library_dir}" REQUIRED)
    find_library(FORESIGHT_GGML_BASE_LIB ggml-base HINTS "${llama_library_dir}" REQUIRED)
    target_compile_definitions(ai_copilot PRIVATE FORESIGHT_USE_GGUF
        "FORESIGHT_LLAMA_BACKEND_DIR=\"${llama_library_dir}\"")
    target_include_directories(ai_copilot SYSTEM PRIVATE "${FORESIGHT_LLAMA_INCLUDE_DIR}")
    target_link_libraries(ai_copilot PRIVATE "${FORESIGHT_LLAMA_LIB}"
        "${FORESIGHT_GGML_LIB}" "${FORESIGHT_GGML_BASE_LIB}")
    if(QNX)
        target_link_options(ai_copilot PRIVATE "LINKER:-rpath-link,${llama_library_dir}")
    endif()
endif()

find_path(FORESIGHT_CURL_INCLUDE curl/curl.h HINTS "$ENV{QNX_TARGET}/usr/include")
if(QNX)
    find_library(FORESIGHT_CURL_LIB curl HINTS "$ENV{QNX_TARGET}/aarch64le/usr/lib")
elseif(UNIX)
    find_library(FORESIGHT_CURL_LIB curl)
endif()
if(FORESIGHT_CURL_INCLUDE AND FORESIGHT_CURL_LIB)
    target_compile_definitions(ai_copilot PRIVATE FORESIGHT_USE_CURL)
    target_include_directories(ai_copilot PRIVATE ${FORESIGHT_CURL_INCLUDE})
    target_link_libraries(ai_copilot PRIVATE ${FORESIGHT_CURL_LIB})
endif()
