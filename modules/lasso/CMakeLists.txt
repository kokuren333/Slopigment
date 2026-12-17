# SPDX-License-Identifier: Apache-2.0
if(NOT TARGET studio_transform)
    return()
endif()

# Use the same version and operation names in dispatch and offline discovery.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/operations.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operations.json" LASSO_JSON)
string(JSON LASSO_VERSION GET "${LASSO_JSON}" version)
string(JSON LASSO_STAGE GET "${LASSO_JSON}" operations 0 id)
string(JSON LASSO_REVIEW GET "${LASSO_JSON}" operations 1 id)
configure_file(catalog.hpp.in lasso_catalog.hpp @ONLY)

add_library(studio_lasso STATIC module.cpp raster.cpp)
target_link_libraries(studio_lasso PUBLIC studio_contract studio_transform)
target_include_directories(studio_lasso PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(studio_lasso PUBLIC cxx_std_20)

if(BUILD_TESTING)
    add_executable(wave_lasso_test test.cpp raster_test.cpp)
    target_link_libraries(wave_lasso_test PRIVATE studio_lasso)
    if(TARGET assistant_core)
        # Replay the JSON examples with the repository's parser in top-level builds.
        target_sources(wave_lasso_test PRIVATE examples_test.cpp)
        target_link_libraries(wave_lasso_test PRIVATE assistant_core)
        target_compile_definitions(wave_lasso_test PRIVATE LASSO_REPLAY_EXAMPLES)
    endif()
    if(MSVC)
        target_compile_options(wave_lasso_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(wave_lasso_test PRIVATE -UNDEBUG)
    endif()
    add_test(NAME wave_lasso COMMAND wave_lasso_test)
endif()
