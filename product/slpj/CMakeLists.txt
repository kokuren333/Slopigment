# SPDX-License-Identifier: Apache-2.0
# Keep the existing optional file service out of the portable codec unit.

add_library(product_slpj STATIC module.cpp)
target_link_libraries(product_slpj PUBLIC studio_project studio_integration)
target_compile_features(product_slpj PUBLIC cxx_std_20)

if(BUILD_TESTING)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS format.json)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/format.json" spec)
    string(JSON v1 GET "${spec}" compatibility v1 hex)
    string(JSON v2 GET "${spec}" compatibility v2 hex)
    foreach(test IN ITEMS roundtrip invalid)
        add_executable(slpj_${test} ${test}.cpp)
        target_link_libraries(slpj_${test} PRIVATE product_slpj)
        target_compile_definitions(slpj_${test} PRIVATE SLPJ_V1="${v1}" SLPJ_V2="${v2}")
        add_test(NAME slpj_${test} COMMAND slpj_${test})
    endforeach()
    target_sources(slpj_roundtrip PRIVATE recovery.cpp)
    target_sources(slpj_invalid PRIVATE test_alloc.cpp)
endif()
