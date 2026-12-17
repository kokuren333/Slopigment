// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace slopigment::studio::projectui {
using Path = std::filesystem::path;
using Buffer = std::vector<std::uint8_t>;
using Bytes = std::span<const std::uint8_t>;
struct Stamp {
    std::uintmax_t size;
    std::filesystem::file_time_type modified;
    bool operator==(const Stamp&) const = default;
};
using Version = std::optional<Stamp>; // absent = create only
using Encoder = std::function<bool(const Path&)>;

// Paths originate at the local picker. The default host uses only C++20.
// read and write run on detached workers. Never retain the spans. An existing
// native binding supplies its exact last bytes as an extra conflict check.
Version inspect(const Path&);
Buffer read_file(const Path&, std::size_t limit);
bool publish(const Path&, Version, const Encoder&, Bytes previous = {});
bool write_file(const Path&, Version, Bytes data, Bytes previous);
struct Files {
    std::function<Version(const Path&)> version{inspect};
    std::function<Buffer(const Path&, std::size_t)> read{read_file};
    std::function<bool(const Path&, Version, Bytes, Bytes)> write{write_file};
};
} // namespace slopigment::studio::projectui
