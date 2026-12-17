# SPDX-License-Identifier: Apache-2.0
# The top-level build adds panels only when the brush engine is available.
if(NOT TARGET panel_host)
    return()
endif()

target_sources(product_workbench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/paint.cpp")
target_compile_definitions(product_workbench PUBLIC SLOPIGMENT_LIVEPAINT=1)
target_link_libraries(product_workbench PUBLIC studio_integration studio_color)

# An independent checkout can have the color engine but only a Gray16 view.
# Use the full color view instead as soon as it is part of the product.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../generationui/CMakeLists.txt")
    target_sources(product_workbench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/display.cpp")
    target_compile_definitions(product_workbench PUBLIC SLOPIGMENT_LIVEPAINT_DISPLAY=1)
endif()

if(BUILD_TESTING)
    add_executable(image_livepaint_test test.cpp input_test.cpp)
    target_link_libraries(image_livepaint_test PRIVATE product_gui panel_host panel_brush panel_color assistant_json)
    if(MSVC)
        target_compile_options(image_livepaint_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(image_livepaint_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    endif()
    add_test(NAME image_livepaint COMMAND image_livepaint_test)
endif()
