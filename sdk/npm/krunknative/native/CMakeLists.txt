cmake_minimum_required(VERSION 3.16)
project(kn_sdk_napi C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Locate Node.js N-API headers (<node_api.h>)
if (NOT NODE_INCLUDE_DIR)
    find_program(NODE_EXECUTABLE NAMES node)
    if (NODE_EXECUTABLE)
        execute_process(
            COMMAND "${NODE_EXECUTABLE}" -p "require('path').resolve(process.execPath, '..', '..', 'include', 'node')"
            OUTPUT_VARIABLE _node_inc
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        if (EXISTS "${_node_inc}/node_api.h")
            set(NODE_INCLUDE_DIR "${_node_inc}")
        endif ()
    endif ()
endif ()
if (NOT NODE_INCLUDE_DIR)
    find_path(NODE_INCLUDE_DIR node_api.h PATHS /usr/include/node /usr/local/include/node)
endif ()
if (NOT NODE_INCLUDE_DIR)
    message(FATAL_ERROR "Could not find node_api.h. Pass -DNODE_INCLUDE_DIR=/path/to/node/include/node.")
endif ()

# Path to prebuilt PIC libkn_sdk_server.a and companion static archives
get_filename_component(KN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
if (NOT KN_BUILD_DIR)
    set(KN_BUILD_DIR "${KN_ROOT}/build-sdk-pic")
endif ()

add_library(kn_sdk_napi SHARED kn_sdk_addon.c)
set_target_properties(kn_sdk_napi PROPERTIES
    PREFIX ""
    OUTPUT_NAME "kn_sdk_addon"
    SUFFIX ".node"
)
target_include_directories(kn_sdk_napi PRIVATE
    "${NODE_INCLUDE_DIR}"
    "${KN_ROOT}/sdk/include"
)

if (APPLE)
    target_link_options(kn_sdk_napi PRIVATE -undefined dynamic_lookup)
endif ()

target_link_libraries(kn_sdk_napi PRIVATE
    "${KN_BUILD_DIR}/libkn_sdk_server.a"
    "${KN_BUILD_DIR}/libkn_build_info.a"
    "${KN_BUILD_DIR}/shared/lib/cJSON/libcJSON.a"
    "${KN_BUILD_DIR}/shared/lib/pcg_basic/libpcg_basic.a"
    m
    pthread
)
