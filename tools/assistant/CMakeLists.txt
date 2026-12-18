# SPDX-License-Identifier: Apache-2.0
# The parent adds Slopigment first. No changes or options in the parent are required.
if(NOT TARGET studio_integration)
    message(FATAL_ERROR "Add the repository with SLOPIGMENT_STUDIO=ON before tools/assistant")
endif()
if(NOT TARGET product_ux)
    add_subdirectory(../../product/ux ux)
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/inventory.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/inventory.json" ASSISTANT_INVENTORY)
# Separate adjacent literals keep each individual UTF-8 literal small on MSVC.
string(REPLACE "\n" ")s3_inventory\"\nR\"s3_inventory(" ASSISTANT_INVENTORY "${ASSISTANT_INVENTORY}")
configure_file(inventory.hpp.in inventory.hpp @ONLY)

add_library(assistant_core STATIC catalog.cpp dispatch.cpp brush_profiles.cpp
    input.cpp workflow.cpp render.cpp project.cpp protocol.cpp)
if(TARGET assistant_json)
    add_library(assistant_schema STATIC schema.cpp)
    target_link_libraries(assistant_schema PUBLIC assistant_json)
    target_link_libraries(assistant_core PUBLIC assistant_schema)
else()
    target_sources(assistant_core PRIVATE json.cpp schema.cpp)
endif()
target_link_libraries(assistant_core PUBLIC studio_integration PRIVATE product_ux product_slpj)
target_include_directories(assistant_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(assistant_core PUBLIC cxx_std_20)
add_executable(slopigment_assistant main.cpp)
if(WIN32)
    target_sources(slopigment_assistant PRIVATE ../../platform/cli/windows.cpp)
    target_compile_definitions(slopigment_assistant PRIVATE SLOPIGMENT_WIDE_ENTRY)
    if(MINGW)
        target_link_options(slopigment_assistant PRIVATE -municode)
    endif()
endif()
target_link_libraries(slopigment_assistant PRIVATE assistant_core)
set_target_properties(slopigment_assistant assistant_core PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(assistant_core PUBLIC /utf-8)
else()
    target_compile_options(assistant_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# A single ELF including the C/C++ runtimes where the toolchain supplies static archives.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(CheckLinkerFlag)
    check_linker_flag(CXX "-static" ASSISTANT_HAVE_STATIC)
    option(ASSISTANT_STATIC "Link the standalone assistant statically" ${ASSISTANT_HAVE_STATIC})
    if(ASSISTANT_STATIC)
        target_link_options(slopigment_assistant PRIVATE -static)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(assistant_unit tests/unit.cpp)
    target_link_libraries(assistant_unit PRIVATE assistant_core)
    set_target_properties(assistant_unit PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME assistant_unit COMMAND assistant_unit)
    # Only the independent black-box and source audit tests use a Python standard library.
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    foreach(suite IN ITEMS executable cli mcp examples input stabilization brush_profile brush_registry workflow routes bounds inventory docs export project)
        add_test(NAME assistant_${suite}
            COMMAND "${Python3_EXECUTABLE}" -I -B -S
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance.py" "${suite}"
            "$<TARGET_FILE:slopigment_assistant>" "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(assistant_${suite} PROPERTIES TIMEOUT 90)
    endforeach()
    add_test(NAME assistant_v2_cli_roundtrip
        COMMAND "${Python3_EXECUTABLE}" -I -B -S
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/v2_cli_roundtrip.py"
        "$<TARGET_FILE:slopigment_assistant>")
    set_tests_properties(assistant_v2_cli_roundtrip PROPERTIES TIMEOUT 45)
endif()

if(BUILD_TESTING AND TARGET product_gui)
    add_executable(test_gui_contract tests/gui_contract.cpp tests/gui_actions.cpp tests/gui_trace.cpp)
    target_link_libraries(test_gui_contract PRIVATE product_gui)
    add_test(NAME gui_contract_unit COMMAND test_gui_contract)
    add_test(NAME gui_action_integration COMMAND test_gui_contract --actions)
    set(gui_runtime "${CMAKE_CURRENT_BINARY_DIR}/gui-contract-runtime")
    file(MAKE_DIRECTORY "${gui_runtime}")
    if(UNIX)
        file(CHMOD "${gui_runtime}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    endif()
    set_tests_properties(gui_action_integration PROPERTIES TIMEOUT 60
        ENVIRONMENT "XDG_RUNTIME_DIR=${gui_runtime};TMPDIR=${gui_runtime};TEMP=${gui_runtime};TMP=${gui_runtime}")
    add_test(NAME assistant_gui_parity COMMAND "${Python3_EXECUTABLE}" -I -B -S
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_parity.py"
        "$<TARGET_FILE:test_gui_contract>" "$<TARGET_FILE:slopigment_assistant>" "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(assistant_gui_parity PROPERTIES TIMEOUT 100)
endif()
