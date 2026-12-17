// SPDX-License-Identifier: Apache-2.0
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>

int slopigment_cli(int, char**);

int wmain(int argc, wchar_t** wide) try {
    std::vector<std::string> storage(argc);
    std::vector<char*> argv(argc + 1, nullptr);
    for (int i = 0; i < argc; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, nullptr, 0, nullptr, nullptr);
        if (!n) return 2;
        storage[i].resize(n);
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1,
                                storage[i].data(), n, nullptr, nullptr) != n) return 2;
        argv[i] = storage[i].data();
    }
    return slopigment_cli(argc, argv.data());
} catch (...) {
    return 2;
}
