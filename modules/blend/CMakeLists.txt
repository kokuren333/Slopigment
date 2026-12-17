# SPDX-License-Identifier: Apache-2.0
if(NOT TARGET studio_color)
    return()
endif()

add_library(studio_blend STATIC module.cpp)
target_link_libraries(studio_blend PUBLIC studio_contract studio_color)
target_compile_features(studio_blend PUBLIC cxx_std_20)

# Embed the same offline description that a host can read before linking.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/operation.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operation.json" blend_spec)
string(JSON blend_id GET "${blend_spec}" id)
string(JSON blend_version GET "${blend_spec}" version)
string(JSON blend_purpose GET "${blend_spec}" purpose_ja)
configure_file(operation.hpp.in blend_operation.hpp @ONLY)
target_include_directories(studio_blend PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

if(BUILD_TESTING)
    add_executable(wave_blend_test test.cpp)
    target_link_libraries(wave_blend_test PRIVATE studio_blend)
    add_test(NAME wave_blend COMMAND wave_blend_test)
endif()
