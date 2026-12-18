# SPDX-License-Identifier: Apache-2.0
target_sources(product_codex PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/inputs.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/generate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/png.cpp")

if(BUILD_TESTING)
    add_executable(image_imagewire_test test.cpp fixture.cpp)
    target_link_libraries(image_imagewire_test PRIVATE product_gui assistant_json)
    if(MSVC)
        target_compile_options(image_imagewire_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(image_imagewire_test PRIVATE -UNDEBUG)
    endif()
    add_test(NAME image_imagewire COMMAND image_imagewire_test)
    set(wire_tmp "${CMAKE_CURRENT_BINARY_DIR}/imagewire-test-temp")
    file(MAKE_DIRECTORY "${wire_tmp}")
    set_tests_properties(image_imagewire PROPERTIES TIMEOUT 180
        ENVIRONMENT "TMPDIR=${wire_tmp};TEMP=${wire_tmp};TMP=${wire_tmp};CODEX_HOME=${wire_tmp}")
endif()
