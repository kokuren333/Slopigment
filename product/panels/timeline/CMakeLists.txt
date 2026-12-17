# SPDX-License-Identifier: Apache-2.0
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/operations.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operations.json" TIMELINE_OPERATIONS)
configure_file(catalog.cpp.in catalog.cpp @ONLY)

add_library(panel_timeline STATIC timeline.cpp view.cpp input.cpp operations.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/catalog.cpp")
target_compile_features(panel_timeline PUBLIC cxx_std_20)
target_link_libraries(panel_timeline PUBLIC product_workbench studio_exposure PRIVATE assistant_json)
if(NOT MSVC)
    target_compile_options(panel_timeline PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()

if(BUILD_TESTING)
    add_library(dock_timeline_checks OBJECT test.cpp ui_test.cpp)
    target_link_libraries(dock_timeline_checks PRIVATE panel_timeline assistant_json)
    if(MSVC)
        target_compile_options(dock_timeline_checks PRIVATE /UNDEBUG)
    else()
        target_compile_options(dock_timeline_checks PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
    endif()

    add_executable(dock_timeline_test $<TARGET_OBJECTS:dock_timeline_checks>)
    target_link_libraries(dock_timeline_test PRIVATE product_gui panel_timeline assistant_json)
    add_test(NAME dock_timeline COMMAND dock_timeline_test)

    # The same checks can run before the host or the other panels have built.
    add_executable(dock_timeline_unit EXCLUDE_FROM_ALL $<TARGET_OBJECTS:dock_timeline_checks>)
    target_link_libraries(dock_timeline_unit PRIVATE panel_timeline assistant_json)
endif()
