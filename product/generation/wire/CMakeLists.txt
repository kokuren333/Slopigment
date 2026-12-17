# SPDX-License-Identifier: Apache-2.0
target_sources(product_codex PRIVATE generate.cpp)

if(BUILD_TESTING)
    add_executable(test_creative_wire test.cpp fixture.cpp
        ../appclick/fixture.cpp ../imagewire/fixture.cpp)
    target_link_libraries(test_creative_wire PRIVATE product_gui assistant_json)
    add_dependencies(test_creative_wire slopigment_assistant)
    if(WIN32)
        target_sources(test_creative_wire PRIVATE "${PROJECT_SOURCE_DIR}/platform/cli/windows.cpp")
        target_compile_definitions(test_creative_wire PRIVATE SLOPIGMENT_WIDE_ENTRY)
        if(MINGW)
            target_link_options(test_creative_wire PRIVATE -municode)
        endif()
    endif()
    if(MSVC)
        target_compile_options(test_creative_wire PRIVATE /UNDEBUG)
    else()
        target_compile_options(test_creative_wire PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_test(NAME creative_wire COMMAND "${Python3_EXECUTABLE}" -I -B -S
        "${CMAKE_CURRENT_SOURCE_DIR}/run.py" "$<TARGET_FILE:test_creative_wire>"
        "$<TARGET_FILE:slopigment_assistant>")
    set_tests_properties(creative_wire PROPERTIES TIMEOUT 120)
endif()
