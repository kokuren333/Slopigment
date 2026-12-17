# SPDX-License-Identifier: Apache-2.0
# Register once for both the root build and CMAKE_PROJECT_INCLUDE consumers.
function(slopigment_aiworkspace_tests)
    if(BUILD_TESTING AND TARGET product_aiworkspace AND NOT TARGET test_aiworkspace)
        add_executable(test_aiworkspace product/aiworkspace/test.cpp)
        target_link_libraries(test_aiworkspace PRIVATE product_aiworkspace)
        add_test(NAME portable_aiworkspace COMMAND test_aiworkspace)
    endif()
endfunction()
cmake_language(DEFER CALL slopigment_aiworkspace_tests)
