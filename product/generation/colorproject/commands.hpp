// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/slpj/module.hpp"

// Shared writer boundary for the GUI and local project.save / project.open
// transports. All input is typed. No providers, paths, or implicit consent.
namespace slopigment::studio::colorproject {
using slpj::Error;
struct Save {
    Target expected;
    std::uint64_t project_id;
    slpj::Limits limits{};
    [[nodiscard]] Error check(const core::Document& doc) const noexcept {
        if (expected != doc.target()) return Error::Stale;
        if (doc.drawing()) return Error::Busy;
        if (!project_id || project_id == expected.document) return Error::InvalidProjectId;
        return Error::None;
    }
    [[nodiscard]] Error freeze(const core::Document& doc,
                               std::optional<core::RasterSnapshot>& output) const noexcept {
        if (auto e = check(doc); e != Error::None) return e;
        return slpj::freeze(doc, output, limits);
    }
    [[nodiscard]] Error encode(const core::RasterSnapshot& snapshot, slpj::Buffer& output) const noexcept {
        if (!expected.document || expected != snapshot.source()) return Error::Stale;
        return slpj::encode(snapshot, project_id, output, limits);
    }
    [[nodiscard]] Error encode(const core::Document& doc, slpj::Buffer& output) const noexcept {
        if (auto e = check(doc); e != Error::None) return e;
        return slpj::encode(doc, project_id, output, limits);
    }
};

struct Open {
    Target expected; // zero for an empty host
    slpj::Limits limits{};
    integration::SessionOptions options{};
    // May run off-thread. Require an empty output so a caller cannot replace
    // the live session or its storage before checking the target and consent.
    [[nodiscard]] Error prepare(slpj::Bytes bytes, slpj::Opened& candidate) const noexcept {
        if (candidate.session || candidate.storage) return Error::InvalidRequest;
        return slpj::open_next(bytes, expected.document, candidate, limits, options);
    }
    // Check immediately before installing the prepared session on the writer.
    [[nodiscard]] Error check(const core::Document* current, bool replace) const noexcept {
        if (!current) return expected == Target{} ? Error::None : Error::Stale;
        if (current->target() != expected) return Error::Stale;
        if (current->drawing()) return Error::Busy;
        return replace ? Error::None : Error::Denied;
    }
};
} // namespace slopigment::studio::colorproject
