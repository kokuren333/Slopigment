// SPDX-License-Identifier: Apache-2.0
#include "modules/project/test_support_project.hpp"
int main(int argc, char** argv) try {
    using namespace slopigment::studio::project;
    if (argc == 2 && std::string_view(argv[1]) == "--large") {
        round_trip(4096, 4096, 4);
        round_trip(4096, 4096, 8, max_bytes);
        return 0;
    }
    CHECK(argc == 1);
    wire_format();
    reopen();
    independent_edits();
    damaged_records();
    boundaries();
    allocation_tests();
    round_trip(max_side, 1, 1);
    round_trip(1, max_side, 1);
    round_trip(257, 129, 3);
    round_trip(1920, 1080, 2);
    round_trip(4096, 4096, 1);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
