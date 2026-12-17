// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    if (argc != 2 || std::string_view(argv[1]) != "--self-test") {
        std::cerr << "usage: uiqa_win32 --self-test\n";
        return 2;
    }
    const bool mixed = uiqa::qa::run_input_mix_checks(std::cout);
    return uiqa::qa::run_cases(std::cout, uiqa::memory_cases()) && mixed ? 0 : 1;
}
