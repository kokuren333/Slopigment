# SPDX-License-Identifier: Apache-2.0
add_library(panel_provider STATIC provider.cpp)
target_link_libraries(panel_provider PUBLIC product_workbench product_aiworkspace studio_color
                      PRIVATE assistant_json)
target_compile_features(panel_provider PUBLIC cxx_std_20)

if(BUILD_TESTING)
    add_executable(dock_provider_test test.cpp)
    target_link_libraries(dock_provider_test PRIVATE product_gui panel_provider assistant_json)
    if(MSVC)
        target_compile_options(dock_provider_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(dock_provider_test PRIVATE -UNDEBUG)
    endif()
    add_test(NAME dock_provider COMMAND dock_provider_test)
    set_tests_properties(dock_provider PROPERTIES TIMEOUT 60)
endif()
