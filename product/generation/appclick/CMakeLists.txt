# SPDX-License-Identifier: Apache-2.0
target_sources(product_gui PRIVATE studio.cpp connection.cpp protocol.cpp)

if(TARGET SlopigmentInk)
    # Re-stage even when only the assistant was rebuilt.
    add_custom_target(studio_mcp_package
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:SlopigmentInk>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:slopigment_assistant>"
                "$<TARGET_FILE_DIR:SlopigmentInk>/$<TARGET_FILE_NAME:slopigment_assistant>"
        DEPENDS slopigment_assistant VERBATIM)
    add_dependencies(SlopigmentInk studio_mcp_package)
endif()

if(BUILD_TESTING)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_executable(image_appclick_test test.cpp fixture.cpp)
    target_link_libraries(image_appclick_test PRIVATE product_gui)
    add_dependencies(image_appclick_test slopigment_assistant)
    if(WIN32)
        target_sources(image_appclick_test PRIVATE "${PROJECT_SOURCE_DIR}/platform/cli/windows.cpp")
        target_compile_definitions(image_appclick_test PRIVATE SLOPIGMENT_WIDE_ENTRY)
        if(MINGW)
            target_link_options(image_appclick_test PRIVATE -municode)
        endif()
    endif()
    if(NOT MSVC)
        target_compile_options(image_appclick_test PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME image_appclick COMMAND "${Python3_EXECUTABLE}" -I -B -S
        "${CMAKE_CURRENT_SOURCE_DIR}/run.py" "$<TARGET_FILE:image_appclick_test>"
        "$<TARGET_FILE:slopigment_assistant>")
    set_tests_properties(image_appclick PROPERTIES TIMEOUT 90)
endif()
