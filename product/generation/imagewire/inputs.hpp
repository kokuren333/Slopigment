// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/imagewire/wire.hpp"

namespace slopigment::studio::generation::wire {
// Private files for one approved turn. Only names chosen here can be opened.
class Inputs {
    struct File {
        std::string name, absolute, sha256;
        std::size_t size;
        bool matches(const Json& path) const { return path == name || path == absolute; }
    };
    std::vector<File> files_;
public:
    void prepare(const Artwork&, const codex::rpc::Scratch&, Budget);
    assistant::Array content(std::string_view prompt) const;
    void check_message(const Json& item, std::string_view prompt) const;
    void check_origin(const Json& item, codex::rpc::ItemSource) const;
    void check_files(const codex::rpc::Scratch&, Budget) const;
};
} // namespace slopigment::studio::generation::wire
