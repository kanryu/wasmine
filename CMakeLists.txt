cmake_minimum_required(VERSION 3.16)

project(wasmine VERSION 0.1.0 LANGUAGES C)

option(WASMINE_ENABLE_RSP "Build the optional GDB RSP debug layer" ON)
option(WASMINE_BUILD_SHARED "Build wasmine as a shared library" OFF)
option(WASMINE_NO_STDIO "Disable file loading APIs that depend on stdio" OFF)
option(WASMINE_ENABLE_DAP "Build the optional stdio DAP debug layer" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(WASMINE_CORE_SOURCES
    src/core/decoder.c
    src/core/module.c
    src/core/interpreter.c
    src/core/debug_line.c
    src/core/debug_info.c
)

if(WIN32)
    set(WASMINE_PAL_SOURCES src/pal/pal_win32.c)
else()
    set(WASMINE_PAL_SOURCES src/pal/pal_posix.c)
endif()

set(WASMINE_RSP_SOURCES)
if(WASMINE_ENABLE_RSP)
    list(APPEND WASMINE_RSP_SOURCES
        src/debug_rsp/rsp_server.c
        src/debug_rsp/target_desc.c
    )
endif()

set(WASMINE_DAP_SOURCES)
if(WASMINE_ENABLE_DAP AND NOT WASMINE_NO_STDIO)
    list(APPEND WASMINE_DAP_SOURCES src/debug_dap/dap_server.c)
endif()

if(WASMINE_BUILD_SHARED)
    add_library(wasmine SHARED
        ${WASMINE_CORE_SOURCES}
        ${WASMINE_PAL_SOURCES}
        ${WASMINE_RSP_SOURCES}
        ${WASMINE_DAP_SOURCES}
    )
    target_compile_definitions(wasmine
        PUBLIC WASMINE_SHARED
        PRIVATE WASMINE_BUILDING
    )
else()
    add_library(wasmine STATIC
        ${WASMINE_CORE_SOURCES}
        ${WASMINE_PAL_SOURCES}
        ${WASMINE_RSP_SOURCES}
        ${WASMINE_DAP_SOURCES}
    )
endif()

if(WASMINE_NO_STDIO)
    target_compile_definitions(wasmine PUBLIC WASMINE_NO_STDIO)
endif()

target_include_directories(wasmine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core
        ${CMAKE_CURRENT_SOURCE_DIR}/src/pal
)

if(WASMINE_ENABLE_RSP)
    target_compile_definitions(wasmine PUBLIC WASMINE_ENABLE_RSP)
    target_include_directories(wasmine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/debug_rsp)
endif()

if(WASMINE_ENABLE_DAP AND NOT WASMINE_NO_STDIO)
    target_compile_definitions(wasmine PUBLIC WASMINE_ENABLE_DAP)
    target_include_directories(wasmine PRIVATE src/debug_dap)
endif()

if(WIN32)
    target_link_libraries(wasmine PRIVATE ws2_32)
endif()

if(MSVC)
    target_compile_options(wasmine PRIVATE /W4)
else()
    target_compile_options(wasmine PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(wasmine_cli src/cli/main.c)
set_target_properties(wasmine_cli PROPERTIES OUTPUT_NAME wasmine)
target_link_libraries(wasmine_cli PRIVATE wasmine)
if(WASMINE_ENABLE_RSP)
    target_include_directories(wasmine_cli PRIVATE src/debug_rsp)
endif()
if(WASMINE_ENABLE_DAP AND NOT WASMINE_NO_STDIO)
    target_include_directories(wasmine_cli PRIVATE src/debug_dap)
endif()

if(MSVC)
    target_compile_options(wasmine_cli PRIVATE /W4)
else()
    target_compile_options(wasmine_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()
