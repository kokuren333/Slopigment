# SPDX-License-Identifier: Apache-2.0
if(NOT TARGET studio_integration)
    return()
endif()

add_library(studio_latency STATIC module.cpp traces.cpp)
target_link_libraries(studio_latency PUBLIC studio_integration)
target_compile_features(studio_latency PUBLIC cxx_std_20)

# Embed the same operation examples for headless hosts without runtime file I/O.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/operations.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operations.json" catalog)
string(JSON catalog_version GET "${catalog}" version)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/latency_catalog.inc"
    CONTENT "R\"latency(${catalog})latency\"\n")
target_include_directories(studio_latency PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

if(BUILD_TESTING)
    add_executable(wave_latency_test test.cpp driver.cpp)
    target_link_libraries(wave_latency_test PRIVATE studio_latency)
    if(MSVC)
        target_compile_options(wave_latency_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(wave_latency_test PRIVATE -UNDEBUG)
    endif()
    if(TARGET product_workbench)
        target_link_libraries(wave_latency_test PRIVATE product_workbench)
        target_compile_definitions(wave_latency_test PRIVATE LATENCY_WORKBENCH)
    endif()
    add_test(NAME wave_latency COMMAND wave_latency_test)
endif()
