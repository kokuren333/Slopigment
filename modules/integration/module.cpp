// SPDX-License-Identifier: Apache-2.0
#include "modules/integration/module.hpp"
#include <array>
#include <atomic>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace slopigment::studio::integration {
namespace {
constexpr std::uint64_t max_pixels = core::Proposal::max_pixels;
constexpr auto max_revision = std::numeric_limits<std::uint64_t>::max();
constexpr std::size_t history_limit = 256;

// Multiple clients can review the same Target. Never reuse their consent IDs.
RequestId next_request_id() {
    static std::atomic<RequestId> last{};
    auto prior = last.load(std::memory_order_relaxed);
    while (prior != std::numeric_limits<RequestId>::max()) {
        if (last.compare_exchange_weak(prior, prior + 1, std::memory_order_relaxed))
            return prior + 1;
    }
    return 0;
}

bool valid_text(const std::string& text, std::size_t limit) {
    if (text.size() > limit) return false;
    bool visible = false;
    for (char byte : text) {
        const auto c = static_cast<unsigned char>(byte);
        if (c < 32 || c == 127) return false;
        if (c != ' ') visible = true;
    }
    return visible;
}

bool valid_scope(const Scope& scope, int width, int height) {
    if (!valid_text(scope.destination, 128) || !valid_text(scope.model, 128)) return false;
    if (scope.kind != Kind::Advice && scope.kind != Kind::Annotation && scope.kind != Kind::Edit)
        return false;
    if (!scope.region) return scope.kind == Kind::Advice;
    const auto b = *scope.region;
    return !b.empty() && b.left >= 0 && b.top >= 0 && b.right <= width && b.bottom <= height
        && std::uint64_t(b.right - b.left) * std::uint64_t(b.bottom - b.top) <= core::Proposal::max_region_pixels;
}

Dab pin(const Annotation& note) {
    return {note.x, note.y, 1, 65535};
}

// Test the whole ink footprint. Only the physical canvas may clip a dab.
bool fits(Dab d, Bounds b, int width, int height) {
    if (!d.alpha || d.radius < 1 || d.radius > Canvas::max_radius ||
        d.x < b.left || d.x >= b.right || d.y < b.top || d.y >= b.bottom) return false;
    return (b.left == 0 || d.x - d.radius >= b.left)
        && (b.top == 0 || d.y - d.radius >= b.top)
        && (b.right == width || d.x + d.radius < b.right)
        && (b.bottom == height || d.y + d.radius < b.bottom);
}

bool valid_result(const Result& result, const Scope& scope, int width, int height) {
    if (const auto* advice = std::get_if<Advice>(&result))
        return scope.kind == Kind::Advice && valid_text(advice->text, 4096);
    if (const auto* note = std::get_if<Annotation>(&result))
        return scope.kind == Kind::Annotation && valid_text(note->note, 4096)
            && fits(pin(*note), *scope.region, width, height);
    const auto* edit = std::get_if<Edit>(&result);
    if (!edit || scope.kind != Kind::Edit || edit->dabs.empty()
        || edit->dabs.size() > core::Proposal::max_dabs)
        return false;
    std::uint64_t work = 0;
    for (auto d : edit->dabs) {
        if (!fits(d, *scope.region, width, height)) return false;
        const auto side = std::uint64_t(2 * d.radius + 1);
        work += side * side;
        if (work > max_pixels) return false;
    }
    return true;
}
} // namespace

Document::Document(LayerModel& layers, std::uint64_t id, std::uint64_t initial_revision)
    : revision(initial_revision), layers_(layers), id_(id) {}

Target Document::target() const {
    return {id_, revision, layers_.selected_id()};
}

std::optional<Adoption> Document::adoption(LayerId layer) const {
    for (const auto& step : history_)
        if (step.after.layer == layer) return step.adoption;
    return std::nullopt;
}

Verdict Document::undo() {
    if (history_.empty()) return Verdict::Invalid;
    const auto before = history_.back().adoption.source;
    const auto after = history_.back().after;
    const auto verdict = check_proposal(target(), after, drawing);
    if (verdict != Verdict::Ready) return verdict;
    if (locked || revision == max_revision) return Verdict::Invalid;
    layers_.select_layer(before.layer);
    layers_.delete_layer(after.layer);
    ++revision;
    history_.pop_back();
    // Keep consecutive proposal steps undoable, without crossing a manual edit.
    if (!history_.empty() && history_.back().after.revision == before.revision)
        history_.back().after.revision = revision;
    return Verdict::Ready;
}

bool Controller::active() const {
    return phase_ == Phase::Prepared || phase_ == Phase::Pending
        || phase_ == Phase::Received || phase_ == Phase::Preview;
}

Controller::View Controller::view(const Document& doc) {
    return {doc.layers_, doc.target(), doc.drawing, doc.locked};
}

RequestId Controller::prepare(const Document& doc, const Scope& scope) {
    return prepare(view(doc), scope);
}

RequestId Controller::prepare(View doc, const Scope& scope) {
    if (active() || check_proposal(doc.target, scope.target, doc.drawing) != Verdict::Ready
        || !valid_scope(scope, doc.layers.width(), doc.layers.height())) return 0;
    const auto id = next_request_id();
    if (!id) return 0;
    scope_ = scope;
    id_ = id;
    width_ = doc.layers.width();
    height_ = doc.layers.height();
    phase_ = Phase::Prepared;
    return id_;
}

const Scope* Controller::scope(RequestId id) const {
    return id == id_ && active() ? &scope_ : nullptr;
}

Verdict Controller::status(const Document& doc) const {
    return status(view(doc));
}

Verdict Controller::status(View doc) const {
    if (!active()) return Verdict::Invalid;
    const auto verdict = check_proposal(doc.target, scope_.target, doc.drawing);
    if (verdict != Verdict::Ready) return verdict;
    if ((doc.locked && scope_.kind != Kind::Advice)
        || doc.layers.width() != width_ || doc.layers.height() != height_)
        return Verdict::Invalid;
    return Verdict::Ready;
}

Verdict Controller::authorize(RequestId id, Consent consent, View doc) const {
    if (phase_ != Phase::Prepared || id != id_ || consent != Consent::Granted)
        return Verdict::Invalid;
    return status(doc);
}

Verdict Controller::dispatch(RequestId id, Consent consent, const Document& doc) {
    const auto verdict = authorize(id, consent, view(doc));
    if (verdict == Verdict::Ready) phase_ = Phase::Pending;
    return verdict;
}

std::optional<Request> Controller::make_request(RequestId id, Consent consent, View doc) {
    if (authorize(id, consent, doc) != Verdict::Ready) return {};
    // Publish only after all allocations succeed. Copy just the selected ink.
    Request request{id, scope_, {}};
    if (scope_.region) {
        const auto b = *scope_.region;
        const core::LayerPixels layer(doc.layers, scope_.target.layer);
        request.alpha.reserve(std::size_t(b.right - b.left) * std::size_t(b.bottom - b.top));
        for (int y = b.top; y < b.bottom; ++y)
            for (int x = b.left; x < b.right; ++x)
                request.alpha.push_back(layer.pixel(x, y).a);
    }
    static_assert(std::is_nothrow_move_constructible_v<Request>);
    phase_ = Phase::Pending;
    return request;
}

bool Controller::receive(RequestId id, Target source, const Result& result) {
    if (phase_ != Phase::Pending || id != id_ || source != scope_.target
        || !valid_result(result, scope_, width_, height_)) return false;
    result_.emplace(result);
    phase_ = Phase::Received;
    return true;
}

bool Controller::viewable(View doc) const {
    const auto live = doc.target;
    return !doc.drawing && live.document == scope_.target.document && live.layer == scope_.target.layer
        && doc.layers.width() == width_ && doc.layers.height() == height_;
}

bool Controller::preview(RequestId id, const Document& doc) {
    return preview(id, view(doc));
}

bool Controller::preview(RequestId id, View doc, const core::Document* validator) {
    if (id != id_ || phase_ != Phase::Received || !viewable(doc)) return false;
    if (scope_.kind != Kind::Advice) {
        const auto each_dab = [&](auto emit) {
            if (const auto* note = std::get_if<Annotation>(&*result_))
                emit(pin(*note));
            else
                for (auto d : std::get<Edit>(*result_).dabs) emit(d);
        };
        if (validator && status(doc) == Verdict::Ready) {
            // receive already bounded the number of dabs. Keep their order,
            // especially where two translucent stamps overlap.
            std::array<core::Dab, core::Proposal::max_dabs> dabs;
            std::size_t count = 0;
            each_dab([&](Dab d) { dabs[count++] = {d.x, d.y, d.radius, d.alpha}; });
            validated_ = validator->validate_proposal(scope_.target, *scope_.region,
                                                      {dabs.data(), count});
            if (!validated_) return false;
        } else {
            // Old revisions can be inspected but never rebound to today's target.
            auto canvas = std::make_unique<Canvas>(width_, height_);
            each_dab([&](Dab d) { canvas->dab({d.x, d.y, d.alpha, true}, d.radius); });
            overlay_ = std::move(canvas);
        }
    }
    phase_ = Phase::Preview;
    return true;
}

const Result* Controller::result(RequestId id) const {
    return id == id_ && phase_ == Phase::Preview ? &*result_ : nullptr;
}

const Canvas* Controller::preview_ink(RequestId id, View doc) const {
    if (!result(id) || !viewable(doc)) return nullptr;
    return validated_ ? &validated_->ink() : overlay_.get();
}

std::optional<Comparison> Controller::compare(RequestId id, const Document& doc, int x, int y) const {
    const auto* ink = preview_ink(id, view(doc));
    if (!ink || x < 0 || y < 0 || x >= width_ || y >= height_)
        return std::nullopt;
    const auto original = doc.layers_.sample_gray(x, y);
    const auto remaining = 65535u - ink->alpha(x, y);
    const auto gray = (std::uint64_t(original) * remaining + 32767u) / 65535u;
    return Comparison{status(doc), original, static_cast<std::uint16_t>(gray)};
}

void Controller::finish(Phase phase) {
    phase_ = phase;
    result_.reset();
    validated_.reset();
    overlay_.reset();
    scope_ = {};
}

bool Controller::reject(RequestId id) {
    if (id != id_ || (phase_ != Phase::Received && phase_ != Phase::Preview)) return false;
    finish(Phase::Rejected);
    return true;
}

bool Controller::cancel(RequestId id) {
    if (id != id_ || !active()) return false;
    finish(Phase::Cancelled);
    return true;
}

std::optional<Proposal> Controller::handoff(RequestId id, View doc) {
    if (!result(id) || !validated_ || status(doc) != Verdict::Ready) return {};
    auto copy = std::make_unique<Canvas>(validated_->ink());
    static_assert(std::is_nothrow_move_constructible_v<Proposal>);
    Proposal proposal{id, std::move(scope_), std::move(*result_), std::move(copy)};
    finish(Phase::HandedOff);
    return proposal;
}

Verdict Controller::apply(RequestId id, Document& doc) {
    if (!result(id) || !overlay_) return Verdict::Invalid;
    const auto verdict = status(doc);
    if (verdict != Verdict::Ready) return verdict;
    // Leave room for this revision and all outstanding undos.
    if (max_revision - doc.revision <= doc.history_.size() + 1) return Verdict::Invalid;
    Adoption adoption{id, scope_.kind, doc.target(), std::nullopt};
    if (const auto* note = std::get_if<Annotation>(&*result_)) adoption.annotation = *note;
    doc.history_.push_back({std::move(adoption), {}});
    try {
        doc.layers_.create_layer();
    } catch (...) {
        doc.history_.pop_back();
        throw;
    }
    // All allocation precedes the transfer of the exact pixels reviewed.
    static_assert(std::is_nothrow_move_assignable_v<Canvas>);
    doc.layers_.selected_canvas() = std::move(*overlay_);
    ++doc.revision;
    doc.history_.back().after = doc.target();
    if (doc.history_.size() > history_limit) doc.history_.pop_front();
    finish(Phase::Applied);
    return Verdict::Ready;
}

Session::Session(std::uint64_t id, int width, int height, SessionOptions options)
    : document_(id, width, height), workspace_(options.viewport, options.left_handed),
      input_(options.pressure), brush_(options.brush), fixed_(options.pressure.fixed) {
    sync_target();
}

Session::Session(std::uint64_t fresh_id, core::RasterSnapshot&& raster, SessionOptions options)
    : document_(fresh_id, std::move(raster)), workspace_(options.viewport, options.left_handed),
      input_(options.pressure), brush_(options.brush), fixed_(options.pressure.fixed) {
    sync_target();
}

void Session::sync_target() {
    const bool comparing = workspace_.comparing();
    const auto target = document_.target();
    const auto undo = document_.undo_layer();
    workspace_.set_history(undo && !document_.locked(*undo), document_.redo_depth() != 0);
    if (!workspace_.set_target(target, document_.locked(target.layer)))
        throw std::logic_error("cannot update the active canvas target");
    track_preview(comparing);
}

void Session::resize(desktop::Viewport viewport) {
    const bool comparing = workspace_.comparing();
    workspace_.resize(viewport);
    track_preview(comparing);
}

void Session::track_preview(bool was_comparing) {
    // A display change need not advance the document revision or leave ink.
    if (was_comparing == workspace_.comparing()) return;
    if (proposals_.validated_) preview_damage_.include(proposals_.validated_->damage());
    else if (proposals_.scope_.region) preview_damage_.include(*proposals_.scope_.region);
}

Bounds Session::take_preview_damage() {
    return std::exchange(preview_damage_, {});
}

std::optional<core::Result> Session::pointer(input::PointerInput p) {
    using input::Action;
    using input::Source;
    if (p.source != Source::Pen && p.source != Source::Mouse) return {};
    const bool down = p.action == Action::Down;
    if (down) {
        if (workspace_.drawing() || workspace_.tool() != desktop::Control::Brush) return {};
    } else if (p.action != Action::Disconnect) {
        // A mapped stroke may have the same pointer number. Only a raw
        // capture can consume a raw continuation, even when pressure is zero.
        if (!input_.busy() || p.source != source_ || workspace_.owner() != p.pointer) return {};
        if (p.action != Action::Update && p.action != Action::Up && p.action != Action::Cancel)
            return {};
    }

    const auto canvas = workspace_.layout().canvas();
    if (canvas.contains(p.x, p.y)) {
        p.x -= canvas.x;
        p.y -= canvas.y;
    } else {
        p.x = p.y = -1;
    }
    if (down && (p.x < 0 || p.y < 0 || p.x >= document_.layers().width()
                 || p.y >= document_.layers().height())) return {};
    if (!fixed_ && p.source == Source::Pen) p.pressure_expected = true;

    // Disconnect is addressed by connection, not by the reported pointer.
    const auto owner = workspace_.owner();
    const auto packet = input_.process_detailed(p);
    if (packet.status == input::InputStatus::Ignored || packet.status == input::InputStatus::Busy)
        return {};
    if (packet.completion) (void)input_.complete(packet.completion);
    const auto& filtered = packet.ink;
    if (p.action == Action::Disconnect && owner) p.pointer = *owner;
    if (down && !input_.busy()) return {};
    if (down) source_ = p.source;

    // Reserve both the document and the layout at contact, even before the
    // filter's first positive sample. An entirely dry contact can be discarded.
    InkEvent event = filtered.value_or(InkEvent{Event::Cancel, p.pointer, {}});
    if (input_.busy()) {
        event.event = down ? Event::Begin : Event::Move;
        if (!filtered) event.sample = {p.x, p.y, 0, true};
    }
    const bool comparing = workspace_.comparing();
    if (!workspace_.route(event)) return capture_lost();
    if (down) {
        track_preview(comparing);
        reviewed_ = 0;
        // An unconsumed UI command cannot survive a return to the canvas.
        if (workspace_.phase() == desktop::Phase::Applying)
            (void)workspace_.report(workspace_.scope()->request, desktop::Report::ApplyFailed);
    }
    try {
        auto result = document_.ink(workspace_.target(), event, brush_, paint_);
        if (result.verdict != Verdict::Ready) (void)capture_lost();
        if (result.committed) sync_target();
        if (down) result.damage.include(take_preview_damage());
        return result;
    } catch (...) {
        // The core rolls back failed stamps. Release the other captures too.
        (void)capture_lost();
        throw;
    }
}

std::optional<core::Result> Session::capture_lost() {
    (void)input_.cancel();
    const auto cancel = workspace_.capture_lost();
    if (!cancel || !document_.drawing()) return {};
    return document_.ink(workspace_.target(), *cancel);
}

core::Result Session::mapped_ink(InkEvent event, Brush brush, WidthDynamics width) {
    if (input_.busy()) return {Verdict::Busy};
    const bool comparing = workspace_.comparing();
    if (!workspace_.route(event)) return {Verdict::Invalid};
    if (event.event == Event::Begin) {
        reviewed_ = 0;
        track_preview(comparing);
    }
    try {
        auto paint = paint_;
        paint.width = width;
        auto result = document_.ink(workspace_.target(), event, brush, paint);
        if (result.verdict != Verdict::Ready) (void)capture_lost();
        if (result.committed) sync_target();
        result.damage.include(take_preview_damage());
        return result;
    } catch (...) {
        (void)capture_lost();
        throw;
    }
}

Verdict Session::set_visible(Target target, bool value) {
    auto result = document_.set_visible(target, value);
    if (result == Verdict::Ready) sync_target();
    return result;
}
Verdict Session::set_opacity(Target target, int value) {
    auto result = document_.set_opacity(target, value);
    if (result == Verdict::Ready) sync_target();
    return result;
}

core::Result Session::undo() {
    auto result = document_.undo(workspace_.target());
    if (result.committed) sync_target();
    result.damage.include(take_preview_damage());
    return result;
}

core::Result Session::redo() {
    auto result = document_.redo(workspace_.target());
    if (result.committed) sync_target();
    result.damage.include(take_preview_damage());
    return result;
}

Verdict Session::create_layer(Target expected) {
    const auto verdict = document_.create_layer(expected);
    if (verdict == Verdict::Ready) sync_target();
    return verdict;
}

Verdict Session::select_layer(Target expected, LayerId layer) {
    const auto verdict = document_.select_layer(expected, layer);
    if (verdict == Verdict::Ready) sync_target();
    return verdict;
}

Verdict Session::set_locked(Target expected, bool locked) {
    const auto verdict = document_.set_locked(expected, locked);
    if (verdict == Verdict::Ready) sync_target();
    return verdict;
}

Controller::View Session::view() const {
    const auto target = document_.target();
    return {document_.layers(), target, document_.drawing(),
            document_.check(target) == Verdict::Invalid};
}

Bounds Session::render(rendering::Gray16View output, Bounds dirty, Bounds clip,
                       RequestId preview_id) const {
    rendering::Preview preview;
    preview.ink = preview_ink(preview_id);
    return rendering::render(document_.layers(), output, dirty, clip, preview);
}

const Canvas* Session::preview_ink(RequestId preview_id) const {
    if (workspace_.comparing() && !preview_id) preview_id = workspace_.scope()->request;
    if (!workspace_.comparing() && presented(preview_id)) preview_id = 0;
    return preview_id ? proposals_.preview_ink(preview_id, view()) : nullptr;
}

RequestId Session::prepare(const Scope& scope) {
    if (scope.kind != Kind::Advice && document_.check(scope.target) != Verdict::Ready) return 0;
    return proposals_.prepare(view(), scope);
}

bool Session::presented(RequestId id) const {
    return workspace_.scope() && workspace_.scope()->request == id;
}

bool Session::present(RequestId id) {
    const auto* scope = proposals_.scope(id);
    if (!scope || proposals_.phase() != Phase::Prepared || presented(id)
        || status() != Verdict::Ready) return false;
    using desktop::Purpose;
    const auto purpose = scope->kind == Kind::Advice ? Purpose::Consult
                       : scope->kind == Kind::Annotation ? Purpose::Annotate : Purpose::Edit;
    desktop::SendScope display{id, scope->target, purpose,
        {scope->destination.begin(), scope->destination.end()},
        {scope->model.begin(), scope->model.end()}, {}};
    if (scope->region) {
        const auto b = *scope->region;
        display.region = desktop::Rect{b.left, b.top, b.right - b.left, b.bottom - b.top};
    }
    const auto& layers = document_.layers();
    return workspace_.prepare(std::move(display), layers.width(), layers.height());
}

desktop::Action Session::activate(desktop::Control control) {
    const bool comparing = workspace_.comparing();
    return handle(workspace_.activate(control), comparing);
}

desktop::Action Session::key(desktop::Key key, bool down) {
    const bool comparing = workspace_.comparing();
    return handle(workspace_.key(key, down), comparing);
}

desktop::Action Session::handle(desktop::Action action, bool was_comparing) {
    using desktop::Action;
    const auto& scope = workspace_.scope();
    if (!scope || !proposals_.scope(scope->request)) return action;
    const auto id = scope->request;
    if (action == Action::Compare && workspace_.comparing()) {
        try {
            if (!preview(id)) {
                (void)workspace_.activate(desktop::Control::Canvas);
                return Action::Ignored;
            }
        } catch (...) {
            (void)workspace_.activate(desktop::Control::Canvas);
            throw;
        }
    }
    // Record the footprint after validation and before discarding a result.
    track_preview(was_comparing);
    if (workspace_.phase() == desktop::Phase::Cancelled) {
        // Cancelling a draft returns Handled, since nothing was sent.
        (void)proposals_.cancel(id);
    } else if (action == Action::Reject) {
        (void)proposals_.reject(id);
    } else if (action == Action::ReviewResults && scope->purpose == desktop::Purpose::Consult) {
        (void)preview(id);
    }
    return action;
}

Verdict Session::status() const {
    return proposals_.status(view());
}

std::optional<Request> Session::dispatch(RequestId id, Consent consent) {
    if (presented(id) && workspace_.phase() != desktop::Phase::Running) return {};
    return proposals_.make_request(id, consent, view());
}

bool Session::receive(RequestId id, Target source, const Result& result) {
    if (!proposals_.receive(id, source, result)) return false;
    if (presented(id)) (void)workspace_.report(id, desktop::Report::Ready);
    else workspace_.result_arrived();
    return true;
}

bool Session::preview(RequestId id) {
    if (presented(id) && !workspace_.comparing()
        && workspace_.scope()->purpose != desktop::Purpose::Consult) return false;
    const auto doc = view();
    if (proposals_.result(id)) {
        if (!proposals_.viewable(doc)) return false;
    } else if (!proposals_.preview(id, doc, &document_)) return false;
    reviewed_ = id;
    return true;
}

core::Result Session::accept(RequestId id) {
    const auto* scope = proposals_.scope(id);
    if (!scope || scope->kind == Kind::Advice) return {Verdict::Invalid};
    const bool desktop_request = presented(id);
    const bool applying = desktop_request && workspace_.phase() == desktop::Phase::Applying;
    core::Result result{status()};
    if (result.verdict == Verdict::Ready
        && (reviewed_ != id || !proposals_.validated_ || (desktop_request && !applying)))
        result.verdict = Verdict::Invalid;
    if (result.verdict == Verdict::Ready) {
        try {
            result = document_.accept(*proposals_.validated_);
        } catch (...) {
            if (applying) (void)workspace_.report(id, desktop::Report::ApplyFailed);
            throw;
        }
    }
    if (applying)
        (void)workspace_.report(id, result.committed ? desktop::Report::Applied
                                                    : desktop::Report::ApplyFailed);
    if (result.committed) {
        proposals_.finish(Phase::Applied);
        sync_target();
    }
    if (result.committed || applying) result.damage.include(take_preview_damage());
    return result;
}

bool Session::reject(RequestId id) {
    if (!presented(id)) return proposals_.reject(id);
    return proposals_.scope(id) && activate(desktop::Control::Reject) == desktop::Action::Reject;
}

bool Session::cancel(RequestId id) {
    if (!presented(id)) return proposals_.cancel(id);
    if (!proposals_.scope(id)) return false;
    (void)activate(desktop::Control::Cancel);
    return proposals_.phase() == Phase::Cancelled;
}

std::optional<Proposal> Session::handoff(RequestId id) {
    if (presented(id)) return {};
    return proposals_.handoff(id, view());
}
} // namespace slopigment::studio::integration
