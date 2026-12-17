# SPDX-License-Identifier: Apache-2.0
# Keep the real GUI, including SlopigmentInk, on the same Session and engines.
target_sources(product_gui PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/worker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/preview.cpp")
target_compile_definitions(product_workbench PUBLIC SLOPIGMENT_GENERATION_UI=1)
target_link_libraries(product_workbench PUBLIC studio_integration studio_color)

if(BUILD_TESTING)
    add_executable(image_generationui_test test.cpp raster_test.cpp)
    target_link_libraries(image_generationui_test PRIVATE product_gui)
    if(MSVC)
        target_compile_options(image_generationui_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(image_generationui_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME image_generationui COMMAND image_generationui_test)
    set_tests_properties(image_generationui PROPERTIES TIMEOUT 60)
endif()
