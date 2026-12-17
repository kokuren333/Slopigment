# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.21)
project(SlopigmentPrivate LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)
if(NOT BUILD_TESTING)
    message(FATAL_ERROR "The private build requires CTest")
endif()

# Use the real targets, sources and tests without changing the normal build.
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(common_only ON)
if(WIN32)
    set(common_only OFF)
    if(NOT CMAKE_GENERATOR STREQUAL "Visual Studio 18 2026" OR
       NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64" OR
       NOT CMAKE_VS_PLATFORM_TOOLSET STREQUAL "v145" OR
       NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        message(FATAL_ERROR "Expected Visual Studio 18 2026, x64, MSVC v145")
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/Brepro>")
    add_link_options(/Brepro /INCREMENTAL:NO)
endif()
add_subdirectory("${root}" app)
get_property(suite DIRECTORY "${root}" PROPERTY TESTS)
if(NOT portable_surface IN_LIST suite)
    message(FATAL_ERROR "Missing portable_surface")
endif()
if(WIN32)
    if(NOT ink_preview IN_LIST suite OR NOT TARGET SlopigmentInk)
        message(FATAL_ERROR "Missing the Windows preview or its self-test")
    endif()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ink-$<CONFIG>.txt"
         CONTENT "$<TARGET_FILE:SlopigmentInk>")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/assistant-$<CONFIG>.txt"
         CONTENT "$<TARGET_FILE:slopigment_assistant>")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/surface-$<CONFIG>.txt"
         CONTENT "$<TARGET_FILE:test_surface>")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/linker.txt" "${CMAKE_LINKER}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/toolchain.txt"
         "CMake ${CMAKE_VERSION}, ${CMAKE_GENERATOR}, ${CMAKE_VS_PLATFORM_NAME}, MSVC ${CMAKE_CXX_COMPILER_VERSION}, SDK ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}\n")
endif()

add_executable(test_winrelease test.cpp)
target_link_libraries(test_winrelease PRIVATE studio_desktop)
target_compile_options(test_winrelease PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
add_test(NAME winrelease_input COMMAND test_winrelease)
add_test(NAME winrelease_common COMMAND "${CMAKE_COMMAND}" "-DCOMMON_ONLY=${common_only}"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/check-ui.cmake")
add_test(NAME winrelease_package COMMAND "${CMAKE_COMMAND}"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/test.cmake")
