// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/timeline/timeline.hpp"
#include <array>
#include <map>
#include <utility>

namespace slopigment::studio::dockui::timeline {

using surface::Id;
using surface::Rect;
using gui::Text;
namespace ex = exposure;

enum Button : Id {
    CreateSheet = 1, Remember, Shorter, Longer, Fps, Undo, Redo, NextGap,
    First, PageBack, Back, Forward, PageNext, Last, Window,
    MakeKey, Assign, Fix, Repeat, MakeBlank, Clear,
    HeadLess, HeadMore, TailLess, TailMore, Earlier, Balance, Later,
    ShorterBlock, LongerBlock,
    Row = 1000 // Row + local frame, independent of page and DPI
};

struct Drawing {
    static constexpr int side = 16;
    std::shared_ptr<const Canvas> pixels;
    Target original;
    std::array<std::uint8_t, side * side> thumb{};
    bool keep{};
    Drawing(const LayerModel&, Target, const Drawing* shared);
};

// Sheet owns the only edit history. Each change can introduce or displace
// at most two drawing IDs. Retain those while that step is undoable.
struct Draft {
    explicit Draft(Target target) : sheet(target.document, target.layer, shot) {}
    static constexpr ex::ShotId shot = 1;
    mutable ex::Sheet sheet; // Sheet::invoke includes read-only queries
    Setup setup{};
    Frame selected{}, radius{1};
    DrawingId opening{}, next{1};
    std::map<DrawingId, Drawing> drawings;
    using Change = std::pair<DrawingId, DrawingId>;
    std::array<Change, ex::Sheet::max_history> refs{};
    void retain(const Snapshot& before, Change change);
    [[nodiscard]] bool read(Snapshot&) const;
    [[nodiscard]] Result apply(const Context&, Origin, const Request&, const Snapshot&,
                               std::size_t available_tiles);
};

struct Binding {
    surface::Action hit;
    Command command;
};
struct Capture {
    Id id{};
    std::uint32_t pointer{};
    Origin origin{};
    Id preview{};
};

struct Timeline::Impl {
    using Layer = std::pair<std::uint64_t, LayerId>;
    std::map<Layer, Draft> drafts;
    [[nodiscard]] static Layer layer(Target t) { return {t.document, t.layer}; }
    [[nodiscard]] const Draft* find(Target t) const;
    [[nodiscard]] std::size_t available_tiles() const;
    // Metadata only. Invalidated on every local change and target switch.
    std::optional<Snapshot> cached;
    [[nodiscard]] const Snapshot* current(const Context&);

    // Only bindings for the last layout. No borrowed references into a View.
    Rect rect{};
    int dpi{};
    Target rendered{};
    std::uint64_t revision{};
    std::vector<Binding> bindings;
    std::optional<Capture> capture;
    Id focus{};
    [[nodiscard]] const Binding* find_control(Id id) const;
    [[nodiscard]] Id row_at(int x, int y) const;
    [[nodiscard]] View paint(const Context&, const Snapshot&);
};

[[nodiscard]] Verdict guard(const Context&, Target expected);
[[nodiscard]] Result refused(Verdict);
[[nodiscard]] bool valid_origin(Origin);
[[nodiscard]] bool is_view_command(const Command&);
[[nodiscard]] bool editable(const Snapshot&, Frame);

} // namespace slopigment::studio::dockui::timeline
