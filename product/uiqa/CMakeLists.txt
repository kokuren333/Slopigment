# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)
get_filename_component(uiqa_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(SlopigmentUiQA LANGUAGES CXX)
    enable_testing()
    # Reuse the product libraries, without registering the preview's own tests.
    set(BUILD_TESTING OFF)
    set(CMAKE_CXX_EXTENSIONS OFF)
    add_subdirectory("${uiqa_root}" studio EXCLUDE_FROM_ALL)
endif()

if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()

add_library(uiqa_cases STATIC interactions.cpp review.cpp studio.cpp)
target_link_libraries(uiqa_cases PUBLIC studio_integration studio_qa
                      PRIVATE product_gui studio_transform studio_aihost studio_aiprompt)

add_executable(uiqa main.cpp psd.cpp)
target_link_libraries(uiqa PRIVATE uiqa_cases product_gui studio_bridge studio_project)
target_compile_definitions(uiqa PRIVATE UIQA_BUILD_ROOT="${uiqa_root}/build-local")
foreach(test IN ITEMS surface desktop pen selection prompt consent review file workbench f8 psd)
    add_test(NAME uiqa_${test} COMMAND uiqa ${test})
    set_tests_properties(uiqa_${test} PROPERTIES TIMEOUT 30)
endforeach()
set_tests_properties(uiqa_psd PROPERTIES TIMEOUT 120)

# The private Windows project embeds the root without the CLI subproject.
if(TARGET test_qa)
    add_test(NAME session_input_mix COMMAND test_qa --check-input-mix)
endif()
add_test(NAME session_ownership COMMAND uiqa --check-ownership)

# Include the real window host in the existing widget scan even on Linux.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.21)
    add_test(NAME uiqa_boundary COMMAND "${CMAKE_COMMAND}"
        -P "${uiqa_root}/product/winrelease/check-ui.cmake")
endif()

add_executable(uiqa_perf perf.cpp)
target_link_libraries(uiqa_perf PRIVATE studio_integration)

# Same in-memory checks on every host, including the default App. Neither
# the native entry point nor the file fixtures are part of this driver.
add_executable(uiqa_win32 smoke.cpp)
target_link_libraries(uiqa_win32 PRIVATE uiqa_cases)
add_test(NAME uiqa_win32 COMMAND uiqa_win32 --self-test)
set_tests_properties(uiqa_win32 PROPERTIES TIMEOUT 30)
