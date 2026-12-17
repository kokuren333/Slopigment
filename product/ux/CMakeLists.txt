# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)

# Also usable via add_subdirectory(product/ux) after studio_integration.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(SlopigmentUX LANGUAGES CXX)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
    add_subdirectory(../.. studio)
endif()

add_library(product_ux STATIC module.cpp)
target_link_libraries(product_ux PUBLIC studio_integration)
target_compile_features(product_ux PUBLIC cxx_std_20)
target_compile_options(product_ux PUBLIC "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
if(BUILD_TESTING)
    add_executable(test_ux test.cpp)
    target_link_libraries(test_ux PRIVATE product_ux)
    add_test(NAME portable_ux COMMAND test_ux)
endif()
