// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "test_support.hpp"
#include <chrono>
#include <filesystem>

// Accept neither an input file nor a destination from the command line or desktop.
// A collision fails the run. Cleanup only touches our own fixed fixture names.
struct Scratch {
    const std::filesystem::path dir;
    Scratch() : dir(std::filesystem::path(u8"" UIQA_BUILD_ROOT) /
        ("uiqa-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        namespace fs = std::filesystem;
        fs::create_directory(dir.parent_path());
        CHECK(fs::canonical(dir.parent_path()) == dir.parent_path());
        CHECK(fs::create_directory(dir));
    }
    Scratch(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ec;
        for (auto name : {"first.slpj", "second.slpj", "test.png", "source.psd", "edited.psd"})
            std::filesystem::remove(dir / name, ec);
        std::filesystem::remove(dir, ec);
    }
};
