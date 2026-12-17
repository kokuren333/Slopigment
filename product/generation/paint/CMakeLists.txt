# SPDX-License-Identifier: Apache-2.0
target_sources(product_codex PRIVATE paint.cpp strokes.cpp)
target_link_libraries(product_codex PRIVATE assistant_schema studio_color)

if(BUILD_TESTING)
    add_executable(creative_paint_test test.cpp fixture.cpp)
    target_link_libraries(creative_paint_test PRIVATE product_codex assistant_json)
    if(MSVC)
        target_compile_options(creative_paint_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(creative_paint_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()

    # Only the offline copy of this test executable is visible to CLI discovery.
    set(runtime "${CMAKE_CURRENT_BINARY_DIR}/paint-test-temp")
    file(MAKE_DIRECTORY "${runtime}")
    if(UNIX)
        file(CHMOD "${runtime}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    endif()
    add_test(NAME creative_paint COMMAND creative_paint_test --test "$<TARGET_FILE_NAME:creative_paint_test>"
             WORKING_DIRECTORY "$<TARGET_FILE_DIR:creative_paint_test>")
    set_tests_properties(creative_paint PROPERTIES TIMEOUT 90
        ENVIRONMENT "PATH=${runtime};NPM_CONFIG_PREFIX=${runtime};HOME=${runtime};CODEX_HOME=${runtime};USERPROFILE=${runtime};APPDATA=${runtime};LOCALAPPDATA=${runtime};TMPDIR=${runtime};TEMP=${runtime};TMP=${runtime}")
endif()
