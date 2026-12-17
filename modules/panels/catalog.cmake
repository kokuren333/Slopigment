# SPDX-License-Identifier: Apache-2.0
# Embed one offline guide. Generate dispatch IDs and executable examples from
# its positional arguments so the test exercises the shipped examples.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/operations.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/operations.json" guide)
set(entries "")
set(checks "")
set(names "")
string(JSON version GET "${guide}" version)
string(JSON count LENGTH "${guide}" operations)
math(EXPR last "${count} - 1")
foreach(i RANGE ${last})
    string(JSON op GET "${guide}" operations ${i})
    foreach(key IN ITEMS type id step example)
        string(JSON ${key} GET "${op}" ${key})
    endforeach()
    # Examples use aggregate arrays of numbers, booleans and direction.
    string(REPLACE "[" "{" args "${example}")
    string(REPLACE "]" "}" args "${args}")
    string(REPLACE "\"right_to_left\"" "Direction::RightToLeft" args "${args}")
    string(REPLACE "\"left_to_right\"" "Direction::LeftToRight" args "${args}")
    string(APPEND entries
        "    {\"${id}\", ${version}, ${step}, []() -> Command { return ${type}${args}; }},\n")
    string(APPEND checks
        "static_assert(std::is_same_v<std::variant_alternative_t<${i}, Command>, ${type}>);\n")
endforeach()

string(JSON count LENGTH "${guide}" errors)
math(EXPR last "${count} - 1")
foreach(i RANGE ${last})
    string(JSON code MEMBER "${guide}" errors ${i})
    string(JSON type GET "${guide}" errors "${code}" 0)
    string(APPEND names "    case Status::${type}: return \"${code}\";\n")
endforeach()
configure_file(guide.hpp.in panels_guide.hpp @ONLY)
