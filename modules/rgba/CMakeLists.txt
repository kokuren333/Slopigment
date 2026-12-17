# SPDX-License-Identifier: Apache-2.0
if(NOT TARGET studio_color)
    return()
endif()

add_library(studio_rgba STATIC module.cpp operations.cpp)
target_link_libraries(studio_rgba PUBLIC studio_contract studio_color)
target_compile_features(studio_rgba PUBLIC cxx_std_20)

if(BUILD_TESTING)
    add_executable(wave_rgba_test test.cpp precision_test.cpp allocation_test.cpp)
    target_link_libraries(wave_rgba_test PRIVATE studio_rgba)
    if(MSVC)
        target_compile_options(wave_rgba_test PRIVATE /UNDEBUG)
    else()
        target_compile_options(wave_rgba_test PRIVATE -UNDEBUG)
    endif()
    add_test(NAME wave_rgba COMMAND wave_rgba_test)
endif()
