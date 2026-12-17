# SPDX-License-Identifier: Apache-2.0
if(NOT TARGET studio_brush OR NOT TARGET studio_color OR NOT TARGET slopigment_pigment)
    return()
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/operations.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operations.json" WETBRUSH_CATALOGUE)
string(JSON WETBRUSH_VERSION GET "${WETBRUSH_CATALOGUE}" version)
configure_file(catalogue.cpp.in catalogue.cpp @ONLY)

add_library(studio_wetbrush STATIC module.cpp "${CMAKE_CURRENT_BINARY_DIR}/catalogue.cpp")
target_link_libraries(studio_wetbrush PUBLIC studio_contract studio_brush studio_color slopigment_pigment)
target_compile_features(studio_wetbrush PUBLIC cxx_std_20)

if(BUILD_TESTING)
    add_executable(wave_wetbrush_test test.cpp)
    target_link_libraries(wave_wetbrush_test PRIVATE studio_wetbrush)
    add_test(NAME wave_wetbrush COMMAND wave_wetbrush_test)
endif()
