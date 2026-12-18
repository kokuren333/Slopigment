// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include "modules/core/module.hpp"
#include "modules/desktop/module.hpp"
#include "modules/input/module.hpp"
#include "modules/rendering/module.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace slopigment::studio::integration { class Session; }
namespace slopigment::studio::creative {
struct Proposal;
core::Result accept(integration::Session&, const Proposal&);
}
namespace slopigment::studio::generation {
struct Placement;
struct Paint;
core::Result accept(integration::Session&, const Placement&);
void set_paint(integration::Session&, Paint);
}

namespace slopigment::studio::integration {
using RequestId = std::uint64_t;
enum class Kind { Advice, Annotation, Edit };
enum class Consent { None, Granted };
enum class Phase { Idle, Prepared, Pending, Received, Preview, Rejected, Cancelled, Applied, HandedOff };

struct Scope {
    Target target;
    Kind kind{};
    std::string destination, model; // display labels only
    std::optional<Bounds> region;    // half-open document pixels, absent for text alone
};

struct Advice { std::string text; };
struct Annotation { int x{}, y{}; std::string note; }; // one pin and its explanation
struct Dab { int x{}, y{}, radius{}; std::uint16_t alpha{}; };
struct Edit { std::vector<Dab> dabs; };
using Result = std::variant<Advice, Annotation, Edit>;

// Detached, row-major alpha from the approved region of the selected layer.
// A text-only request has no pixels. There is no provider callback.
struct Request {
    RequestId id;
    Scope scope;
    std::vector<std::uint16_t> alpha;
};

// Detached export only. Session::accept commits to the live document instead.
struct Proposal {
    RequestId id;
    Scope scope;
    Result result;
    std::unique_ptr<const Canvas> overlay;
};

struct Comparison {
    Verdict verdict; // Stale permits inspection of an older revision on the same layer
    std::uint16_t original, proposed;
};

struct Adoption {
    RequestId request;
    Kind kind;
    Target source;
    std::optional<Annotation> annotation;
};

// One live adapter per document. The host advances revision for all other edits
// (including undo), and supplies current pen and layer lock state on the same thread.
class Document {
public:
    Document(LayerModel& layers, std::uint64_t id, std::uint64_t initial_revision = 0);
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    std::uint64_t revision;
    bool drawing{}, locked{};
    [[nodiscard]] Target target() const;
    [[nodiscard]] std::optional<Adoption> adoption(LayerId) const;
    [[nodiscard]] std::size_t undo_depth() const { return history_.size(); }
    [[nodiscard]] Verdict undo();

private:
    friend class Controller;
    struct Step { Adoption adoption; Target after; };
    LayerModel& layers_;
    const std::uint64_t id_;
    std::deque<Step> history_;
};

// One outstanding request. Route all events, including delayed replies, through
// the originating controller. No operation starts a worker or performs I/O.
class Controller {
public:
    Controller() = default;
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    // Zero means refused. A new scope always needs a new ID and consent.
    [[nodiscard]] RequestId prepare(const Document&, const Scope&);
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] const Scope* scope(RequestId) const;
    [[nodiscard]] Verdict status(const Document&) const; // live target check for an active request
    [[nodiscard]] Verdict dispatch(RequestId, Consent, const Document&);
    [[nodiscard]] bool receive(RequestId, Target, const Result&);

    [[nodiscard]] bool preview(RequestId, const Document&);
    [[nodiscard]] const Result* result(RequestId) const;
    [[nodiscard]] std::optional<Comparison> compare(RequestId, const Document&, int x, int y) const;
    [[nodiscard]] bool reject(RequestId);
    [[nodiscard]] bool cancel(RequestId);
    [[nodiscard]] Verdict apply(RequestId, Document&);

private:
    friend class Session;
    // A read-only view for one call. The session never lends out a writer.
    struct View {
        const LayerModel& layers;
        Target target;
        bool drawing, locked;
    };
    static View view(const Document& doc);
    RequestId prepare(View, const Scope&);
    Verdict status(View) const;
    Verdict authorize(RequestId, Consent, View) const;
    std::optional<Request> make_request(RequestId, Consent, View);
    bool preview(RequestId, View, const core::Document* validator = nullptr);
    const Canvas* preview_ink(RequestId, View) const;
    std::optional<Proposal> handoff(RequestId, View);
    [[nodiscard]] bool active() const;
    [[nodiscard]] bool viewable(View) const;
    void finish(Phase);

    RequestId id_{};
    Phase phase_ = Phase::Idle;
    Scope scope_{};
    int width_{}, height_{};
    std::optional<Result> result_;
    // Live sessions render the exact object that the core will accept.
    std::optional<core::Proposal> validated_;
    // Detached controller or read-only comparison of a stale result.
    std::unique_ptr<Canvas> overlay_;
};

struct SessionOptions {
    desktop::Viewport viewport{};
    bool left_handed{};
    Brush brush{};
    PressureCurve pressure{}; // fixed opts into a pen with no pressure axis
};

// One window and one document on a single event thread. Use a different
// session and document ID for practice. Host actions such as Undo are requests.
class Session {
public:
    Session(std::uint64_t id, int width, int height, SessionOptions options = {});
    // Fresh workspace, capture state, proposals and history over exact pixels.
    Session(std::uint64_t fresh_id, core::RasterSnapshot&& raster, SessionOptions options = {});
    [[nodiscard]] const core::Document& document() const { return document_; }
    [[nodiscard]] const desktop::Workspace& workspace() const { return workspace_; }
    void resize(desktop::Viewport viewport);
    desktop::Action activate(desktop::Control control);
    desktop::Action key(desktop::Key key, bool down = true);
    // For hosts which already performed hit testing, zoom mapping and calibration.
    // Width dynamics, like the brush, are captured only on Begin.
    [[nodiscard]] core::Result mapped_ink(InkEvent event, Brush brush, WidthDynamics width = {});
    [[nodiscard]] Verdict set_visible(Target, bool);
    [[nodiscard]] Verdict set_opacity(Target, int);

    // Client pixels in, document pixels out. Canvas origin is the page origin,
    // at 1:1 scale. An ignored packet returns no result.
    [[nodiscard]] std::optional<core::Result> pointer(input::PointerInput packet);
    [[nodiscard]] std::optional<core::Result> capture_lost();
    [[nodiscard]] core::Result undo();
    [[nodiscard]] core::Result redo();
    [[nodiscard]] Verdict create_layer(Target expected);
    [[nodiscard]] Verdict select_layer(Target expected, LayerId layer);
    [[nodiscard]] Verdict set_locked(Target expected, bool locked);
    // Drain after desktop actions. Pen down, Undo, Redo and acceptance
    // include outstanding comparison changes in their returned damage.
    [[nodiscard]] Bounds take_preview_damage();
    // Follows the desktop comparison toggle. For a headless request, pass
    // its ID to show the proposal. Repaint the scope when switching views.
    [[nodiscard]] Bounds render(rendering::Gray16View, Bounds dirty, Bounds clip,
                                RequestId preview_id = 0) const;

    // The same reviewed overlay used by render(), for color displays. Borrow
    // on the session thread only, until the next mutation. Never serialize it.
    [[nodiscard]] const Canvas* preview_ink(RequestId preview_id = 0) const;
    [[nodiscard]] const Controller& proposals() const { return proposals_; }
    [[nodiscard]] RequestId prepare(const Scope&);
    // Bind an unsent request to the desktop controls. Consume Send and Accept
    // with dispatch and accept on the same turn, like Undo and Redo. Compare,
    // Reject and Cancel are handled directly for both buttons and keys.
    [[nodiscard]] bool present(RequestId);
    [[nodiscard]] Verdict status() const;
    [[nodiscard]] std::optional<Request> dispatch(RequestId, Consent);
    [[nodiscard]] bool receive(RequestId, Target, const Result&);
    [[nodiscard]] bool preview(RequestId);
    // A new pen contact requires another preview before explicit acceptance.
    [[nodiscard]] core::Result accept(RequestId);
    [[nodiscard]] bool reject(RequestId);
    [[nodiscard]] bool cancel(RequestId);
    [[nodiscard]] std::optional<Proposal> handoff(RequestId);

private:
    friend core::Result generation::accept(Session&, const generation::Placement&);
    friend core::Result creative::accept(Session&, const creative::Proposal&);
    friend void generation::set_paint(Session&, generation::Paint);
    core::Document document_;
    desktop::Workspace workspace_;
    input::InputFilter input_;
    input::Source source_{};
    Brush brush_;
    core::BrushPaint paint_{};
    bool fixed_;
    Controller proposals_;
    RequestId reviewed_{};
    Bounds preview_damage_{};

    [[nodiscard]] Controller::View view() const;
    [[nodiscard]] core::Result accept_layer(const generation::Placement&, core::LayerPosition);
    [[nodiscard]] bool presented(RequestId) const;
    desktop::Action handle(desktop::Action, bool was_comparing);
    void track_preview(bool was_comparing);
    void sync_target();
};
} // namespace slopigment::studio::integration
