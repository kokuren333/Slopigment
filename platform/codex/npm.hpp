// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <filesystem>

namespace slopigment::studio::codex::native {
// The optional native package may be nested, hoisted alongside the JS package
// or bundled in the main package. The caller selects the host architecture.
inline std::filesystem::path npm_binary(const std::filesystem::path& main,
                                        const std::filesystem::path& package,
                                        const std::filesystem::path& triple,
                                        const std::filesystem::path& binary) {
    for (const auto& root : {main/"node_modules"/"@openai"/package,main.parent_path()/package,main})
        for (auto bin : {"bin","codex"}) {
            const auto exe = root/"vendor"/triple/bin/binary;
            std::error_code ec;
            if (std::filesystem::is_regular_file(exe,ec)) return exe;
        }
    return {};
}
} // namespace slopigment::studio::codex::native
