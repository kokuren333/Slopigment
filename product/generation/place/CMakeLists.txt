# SPDX-License-Identifier: Apache-2.0
target_sources(product_gui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/place.cpp")

if(BUILD_TESTING)
    add_executable(creative_place_test test.cpp)
    target_link_libraries(creative_place_test PRIVATE product_gui product_slpj)
    add_test(NAME creative_place COMMAND creative_place_test)
endif()
