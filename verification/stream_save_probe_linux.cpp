// SPDX-License-Identifier: Apache-2.0
// Optional Linux measurement/fault injection, not linked into the product.
#include "modules/core/checkpoint.hpp"
#include <chrono>
#include <csignal>
#include <iostream>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace slopigment::studio::core;

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const bool fault = std::string_view(argv[3]) == "limit-write";
    // Same already-decoded source for old/new libraries. Linux fork lets the
    // save-only child's HWM start with the resident document, not decode.
    const auto doc = checkpoint::open(argv[1], 1, {}, ColorCapacity::A4Dense);
    const auto child = fork();
    if (child < 0) return 3;
    if (!child) {
        if (fault) {
            constexpr rlimit bytes{96u * 1024, 96u * 1024};
            if (std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &bytes))
                _exit(4);
        }
        try {
            const auto start = std::chrono::steady_clock::now();
            checkpoint::save(*doc, argv[2], ColorCapacity::A4Dense);
            std::cout << "save_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count() << std::endl;
        } catch (const std::ios::failure&) {
            _exit(fault ? 0 : 6);
        }
        _exit(fault ? 5 : 0);
    }
    rusage metrics{};
    int status{};
    if (wait4(child, &status, 0, &metrics) != child || !WIFEXITED(status) || WEXITSTATUS(status))
        return 7;
    std::cout << "save_child_peak_rss_kib=" << metrics.ru_maxrss << '\n';
}
