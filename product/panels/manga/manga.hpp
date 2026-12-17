// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/panels/module.hpp"
#include "product/panels/api.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace slopigment::studio::dockui::manga {

// The host's identity and the draft's serial are independent. In particular,
// accepting a layout does not advance the ink document's revision.
struct Token {
    Target target;
    std::uint64_t sequence{};
    bool operator==(const Token&) const = default;
};

enum class Mode { Edit, Reading, Guides, Preview };
enum class Guide { Spread, Vertical };
inline constexpr panels::Display phone{360, 640, 8};

struct Reading {
    std::size_t visited{}, out_of_order{}, revisits{};
    bool complete{};
    std::optional<std::uint64_t> elapsed_ms;
    bool operator==(const Reading&) const = default;
};

// Compare first visits to the artist's current layout. Time, if independently
// observed by the caller, never affects the result. Foreign IDs are rejected.
[[nodiscard]] std::optional<Reading> assess_order(
    const panels::Layout&, std::span<const panels::PanelId>,
    std::optional<std::uint64_t> elapsed_ms = {});

struct Area {
    panels::PanelId panel{};
    panels::Rect box_px;
    panels::Status clearance{};
    bool crosses_spine{};
    bool operator==(const Area&) const = default;
};

using LayoutPtr = std::shared_ptr<const panels::Layout>;
struct Snapshot {
    Token token;
    std::uint64_t draft_revision{};
    std::optional<Origin> owner;
    std::size_t undo_depth{}, redo_depth{};
    LayoutPtr draft, candidate; // candidate is null when there is no open edit
    LayoutPtr displayed; // includes comparison and transient drag rejection
    panels::Hit selected;
    int percent{};
    double next_gutter_mm{};
    Mode mode{};
    Guide guide{};
    bool comparing{}, captured{}, recording{};
    Reading reading;
    std::optional<panels::PanelId> reading_cursor;
    std::optional<Area> area;
};

struct Reply {
    panels::Status status;
    Token token;
    LayoutPtr layout;
    std::optional<panels::Hit> hit;
};

// One event thread, one live session, one independent draft per selected
// layer. The session must outlive this adapter. No writer to ink is retained.
class MangaPanel final : public dockui::Panel {
public:
    MangaPanel();
    ~MangaPanel() override;
    [[nodiscard]] gui::Text title() const override;
    [[nodiscard]] View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    // May be called before the first render. A blocked context has no binding.
    [[nodiscard]] std::optional<Snapshot> inspect(const Context&);
    // Same typed requests, operation IDs and versions as panels::operations().
    // Always provide the latest host target AND local sequence from inspect().
    [[nodiscard]] Reply execute_named(const Context&, Token, Origin,
                                      std::string_view id, std::uint32_t version,
                                      const panels::Command&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Offline JSON with local controls, units and runnable examples. The geometry
// command catalog is available separately via panels::operation_guide().
[[nodiscard]] std::string_view operation_guide() noexcept;

} // namespace slopigment::studio::dockui::manga
