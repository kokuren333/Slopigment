// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/exposure/module.hpp"
#include "product/panels/api.hpp"
#include <optional>
#include <string_view>
#include <variant>

namespace slopigment::studio::dockui::timeline {

using exposure::DrawingId;
using exposure::Frame;
using exposure::Kind;

// All frame numbers are one-based and local to this layer's draft shot.
struct Setup {
    Frame frames{24};
    exposure::Rate rate{};
    bool operator==(const Setup&) const = default;
};
struct Opening { bool remember{}; DrawingId expected{}; }; // observed opening, zero if absent
struct Create { Setup setup{}; DrawingId opening{}; };
struct Select { Frame frame{}; };
struct Key { Frame frame{}; };        // capture or promote an existing inbetween
struct Inbetween { Frame frame{}; };  // capture or replace, never a generated image
struct Protect { Frame frame{}; };    // preserve the assigned drawing
struct Reuse { Frame frame{}, from{}; };
struct Blank { Frame frame{}; };      // intentionally absent
struct Pending { Frame frame{}; };    // needs a drawing
struct Review { Frame radius{1}; };
using Command = std::variant<Setup, Opening, Create, Select, Key, Inbetween, Protect,
                             Reuse, Blank, Pending, exposure::Hold, exposure::Retime,
                             Review, exposure::Undo, exposure::Redo>;

struct Request {
    Target expected{};           // observed ink target, not the current selection at execution
    std::uint64_t revision{};    // observed exposure::Sheet revision
    Command command{};
    std::uint32_t version{1};
};
struct Snapshot {
    Target target{};
    std::uint64_t revision{};
    std::size_t undo{}, redo{};
    Setup setup{};
    DrawingId opening{};
    Frame selected{}, radius{1};
    exposure::State sheet{};
    std::vector<exposure::Run> timing;
    Frame left{}, right{};       // keys bounding the inspected interval, if any
    std::vector<Frame> pending;  // only unresolved rows inside that interval
    bool operator==(const Snapshot&) const = default;
};

[[nodiscard]] std::string_view operation_id(const Command&) noexcept;
[[nodiscard]] std::string_view operations_json() noexcept;
[[nodiscard]] std::optional<Request> decode(std::string_view json);

// Serialized on the session's event thread. No live canvas or session is owned.
class Timeline final : public Panel {
public:
    Timeline();
    ~Timeline() override;
    gui::Text title() const override;
    View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    [[nodiscard]] std::optional<Snapshot> inspect(const Context&) const;
    // Resolve an enabled control in the last render to its absolute operation.
    [[nodiscard]] std::optional<Request> request_for(surface::Id) const;
    // Shot-relative clock. Past the end, keep the last key visible.
    [[nodiscard]] std::optional<exposure::View> sample(const Context&, std::uint64_t elapsed_us) const;
    // Raw layer alpha. No value for pending or invalid, zero for intentional blank.
    [[nodiscard]] std::optional<std::uint16_t> alpha(const Context&, Frame, int x, int y) const;
    [[nodiscard]] Result execute(const Context&, Origin, const Request&);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace slopigment::studio::dockui::timeline
