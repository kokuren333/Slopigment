# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)
project(SlopigmentCoreSeed LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    add_compile_options(/utf-8)
endif()

add_library(slopigment_seed STATIC
    canvas.cpp stroke.cpp layer_model.cpp pigment.cpp
    modules/brush/module.cpp modules/color/module.cpp modules/core/module.cpp modules/core/dry_color.cpp modules/core/checkpoint.cpp
    modules/input/module.cpp modules/rendering/module.cpp)
target_compile_features(slopigment_seed PUBLIC cxx_std_20)
target_include_directories(slopigment_seed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

include(CTest)
if(BUILD_TESTING)
    function(seed_test name source)
        add_executable(seed_test_${name} "${source}")
        target_link_libraries(seed_test_${name} PRIVATE slopigment_seed)
        add_test(NAME ${name} COMMAND seed_test_${name})
    endfunction()
    seed_test(canvas test.cpp)
    seed_test(stroke stroke_test.cpp)
    seed_test(layers layer_model_test.cpp)
    seed_test(pressure pressure_test.cpp)
    seed_test(pigment pigment_test.cpp)
    seed_test(brush modules/brush/test.cpp)
    seed_test(color modules/color/test.cpp)
    seed_test(input modules/input/test.cpp)
    seed_test(rendering modules/rendering/test.cpp)
    seed_test(document_smoke verification/document_smoke.cpp)
    seed_test(dry_color_document verification/dry_color_document.cpp)
    add_executable(seed_test_color_checkpoint verification/color_checkpoint.cpp)
    target_link_libraries(seed_test_color_checkpoint PRIVATE slopigment_seed)
    foreach(mode produce reopen malformed)
        add_test(NAME color_checkpoint_${mode} COMMAND seed_test_color_checkpoint
                 ${mode} "${CMAKE_CURRENT_BINARY_DIR}/checkpoint-roundtrip")
    endforeach()
    set_tests_properties(color_checkpoint_produce PROPERTIES FIXTURES_SETUP checkpoint_written)
    set_tests_properties(color_checkpoint_reopen color_checkpoint_malformed
                         PROPERTIES FIXTURES_REQUIRED checkpoint_written)
endif()
