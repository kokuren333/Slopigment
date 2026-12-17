// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/integration/module.hpp"
#include "modules/project/module.hpp"

namespace slopigment::studio::slpj {
using project::Error;
using Buffer = std::vector<std::uint8_t>;
using Bytes = std::span<const std::uint8_t>;
inline constexpr std::uint16_t format_version = project::native_version;
inline constexpr std::uint16_t color_version = project::color_version;

// Independent budgets. Even a clipped 1x1 edge tile costs a full tile in RAM.
struct Limits {
    std::size_t file_bytes{project::default_byte_limit};
    std::size_t tile_bytes{256u * 1024 * 1024};
    std::uint32_t side{project::max_side};
    std::uint64_t pixels{std::uint64_t{project::max_side} * project::max_side};
    std::size_t layers{project::max_layers};
    std::uint64_t padded_pixels{std::uint64_t{project::max_side} * project::max_side * project::max_layers};
};

// Detach only committed pixels for a worker. Retains color layers including
// empty, hidden and mixed ink/RGBA layers. On failure leave output intact.
[[nodiscard]] Error freeze(const core::Document&, std::optional<core::RasterSnapshot>&,
                           Limits = {}) noexcept;

// The host assigns a stable nonzero project ID distinct from the working ID.
// Serialize access to a live document, or encode a detached snapshot elsewhere.
// Errors never replace the previous output.
[[nodiscard]] Error encode(const core::Document&, std::uint64_t project_id, Buffer&,
                           Limits = {}, project::Structure = project::Structure::Raster) noexcept;
[[nodiscard]] Error encode(const core::RasterSnapshot&, std::uint64_t project_id, Buffer&,
                           Limits = {}, project::Structure = project::Structure::Raster) noexcept;

struct Opened {
    std::uint64_t project_id{};
    std::unique_ptr<integration::Session> session;
    std::unique_ptr<project::Session> storage{}; // only for open_file
};

// Accept native v2/v3 and exactly representable RGBA8 v1. Use project::decode
// for general v1 RGBA8. Keep the input stable and supply a new ID on every
// open. Only a fully initialized, idle session replaces the destination.
[[nodiscard]] Error open(Bytes input, std::uint64_t fresh_document, Opened&,
                         Limits = {}, integration::SessionOptions = {}) noexcept;
[[nodiscard]] Error open_next(Bytes input, std::uint64_t last_document, Opened&,
                              Limits = {}, integration::SessionOptions = {}) noexcept;

// File service is optional. Reopen a saved file or explicitly selected
// recovery copy. Resume the envelope's revision, never auto-promote a copy.
[[nodiscard]] Error open_file(const project::Binding&, project::Source, Opened&,
                              Limits = {}, integration::SessionOptions = {}) noexcept;
// Freeze a committed snapshot for the bound writer. Publish explicitly via
// project::Session::publish (Saved or Recovery) on the serialized I/O owner.
[[nodiscard]] Error capture(const project::Session&, const core::RasterSnapshot&,
                            project::Snapshot&, Limits = {},
                            project::Structure = project::Structure::Raster) noexcept;
} // namespace slopigment::studio::slpj
