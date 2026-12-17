# SPDX-License-Identifier: Apache-2.0
target_sources(studio_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stack.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/paint.cpp")
target_compile_definitions(studio_core PRIVATE SLOPIGMENT_CHROMA=1)
target_link_libraries(studio_core PUBLIC studio_color)
target_sources(studio_integration PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/session.cpp")

if(BUILD_TESTING)
    add_executable(image_chroma_test test.cpp composition_test.cpp pen_test.cpp allocation_test.cpp)
    target_link_libraries(image_chroma_test PRIVATE studio_integration image_placement)
    add_test(NAME image_chroma COMMAND image_chroma_test)
endif()
