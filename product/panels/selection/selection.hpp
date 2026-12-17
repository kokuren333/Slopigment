// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/api.hpp"
#include "modules/lasso/module.hpp"
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace slopigment::studio::dockui::selection {

// Local control IDs. Stage is the draggable paper in the dock. Review is read-only.
enum class Action : surface::Id {
    Lasso = 1, Draw = 2, Replace = 3, Add = 4, Subtract = 5, Intersect = 6,
    Page = 7, Detail = 8, Stage = 9, Undo = 10, Redo = 11, Clear = 12,
    Cancel = 13, Apply = 14, Review = 15
};

[[nodiscard]] std::string_view operation(Action) noexcept;
[[nodiscard]] std::string_view operations_json() noexcept;

// The live document target and the panel sequence are independent. Selection
// edits never advance the ink revision. Get a fresh token after each command.
struct Token {
    Target target{};
    std::uint64_t sequence{};
    bool operator==(const Token&) const = default;
};

struct State {
    Token token{};
    lasso::Mode mode{lasso::Mode::Replace};
    bool detail{}, captured{};
    std::optional<Origin> owner{}; // Present only while reviewing a staged mask.
    Bounds bounds{};               // Tight, in source pixels, including a draft.
    std::size_t selected{}, committed{}, undo{}, redo{};
};

// All spans are borrowed for one call. The mode comes from the checked state.
struct Stage { std::span<const lasso::Contour> contours; };
using Arguments = std::variant<std::monostate, Stage, lasso::Review>;
struct Request {
    Token expected;
    Origin origin;
    std::string_view id;
    std::uint32_t version{1};
    Arguments arguments{};
};
struct Reply {
    Result result;
    State state;
    Bounds region{}; // Review only. The returned samples belong to the caller.
    std::size_t selected{};
    std::vector<lasso::ReviewPixel> pixels{};
    std::optional<lasso::Comparison> comparison{};
};

struct CanvasInput {
    input::PointerInput event; // Absolute client coordinates, before workbench routing.
    Target expected;
    Origin origin{Origin::Human};
};

struct CanvasOverlay {
    lasso::Status status{lasso::Status::Ok};
    surface::List paint{};
};

// One writer, one panel from make_selection() per live session. Session and
// workspace outlive the panel. The editor owns only the selection and its UI.
class Editor : public Panel {
public:
    [[nodiscard]] virtual State state(const Context&) const = 0;
    [[nodiscard]] virtual Reply execute(Context&, Tools&, const Request&) = 0;

    // While tools.lasso is set, offer canvas packets here before inking.
    // Keep routing the captured stream, including out-of-paper samples.
    virtual Result canvas(Context&, Tools&, const CanvasInput&) = 0;
    virtual void capture_lost(std::optional<std::uint32_t> pointer = {}) = 0;
    // For a host repaint after restoring the underlying paper. The clip and
    // all returned operations use absolute client pixels. No document writes.
    [[nodiscard]] virtual CanvasOverlay overlay(const Context&, const Tools&, surface::Rect clip) = 0;
    // Borrowed source-edge vertices for host feedback until the next event.
    [[nodiscard]] virtual std::span<const lasso::Point> trace() const = 0;
};

[[nodiscard]] inline Editor* editor(Panel& panel) noexcept {
    return dynamic_cast<Editor*>(&panel);
}

} // namespace slopigment::studio::dockui::selection
