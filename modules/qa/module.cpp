// SPDX-License-Identifier: Apache-2.0
#include "modules/qa/module.hpp"
#ifdef SLOPIGMENT_QA_BRIDGE
#include "modules/bridge/module.hpp"
#endif
#include "modules/brush/module.hpp"
#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include "modules/core/module.hpp"
#include "modules/desktop/module.hpp"
#include "modules/docking/module.hpp"
#include "modules/input/module.hpp"
#include "modules/integration/module.hpp"
#include "modules/project/module.hpp"
#include "modules/psd/module.hpp"
#include "modules/recording/module.hpp"
#include "modules/rendering/module.hpp"
#include "modules/sprite/module.hpp"
#include "pressure.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slopigment::studio::qa {
std::optional<std::size_t> first_sample_difference(std::span<const Sample> original,
                                                  std::span<const Sample> replay) noexcept {
    const auto common = std::min(original.size(), replay.size());
    for (std::size_t i = 0; i < common; ++i) {
        const auto& a = original[i];
        const auto& b = replay[i];
        if (a.x != b.x || a.y != b.y || a.pressure != b.pressure || a.contact != b.contact)
            return i;
    }
    if (original.size() != replay.size()) return common;
    return std::nullopt;
}

void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void expect(Verdict actual, Verdict expected, const char* operation) {
    if (actual == expected) return;
    constexpr std::array names{"Ready", "Busy", "Stale", "Invalid"};
    throw std::runtime_error(std::string(operation) + " expected " +
        names.at(static_cast<std::size_t>(expected)) + ", got " +
        names.at(static_cast<std::size_t>(actual)));
}

namespace {
std::vector<std::uint16_t> pixels(const Canvas& canvas, int width, int height) {
    std::vector<std::uint16_t> result;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            result.push_back(canvas.alpha(x, y));
    return result;
}
} // namespace

Snapshot snapshot(const LayerModel& model, Target target, std::size_t undo) {
    require(model.selected_id() == target.layer, "target and selection differ");
    Snapshot state{target, undo, {}, {}};
    for (std::size_t i = 0; i < model.layer_count(); ++i) {
        const auto layer = model.layer_at(i);
        state.layers.push_back({layer.id, layer.visible, layer.opacity, 0, {}});
        if (layer.id != LayerModel::paper_id) {
            const auto& canvas = model.canvas(layer.id);
            auto& entry = state.layers.back();
            entry.tiles = canvas.tile_count();
            entry.alpha = pixels(canvas, model.width(), model.height());
        }
    }
    for (int y = 0; y < model.height(); ++y)
        for (int x = 0; x < model.width(); ++x)
            state.gray.push_back(model.sample_gray(x, y));
    return state;
}

namespace {
void ink() {
    constexpr std::uint32_t pointer = 0x8000'0001u;
    constexpr InkEvent trace[]{
        {Event::Begin, pointer, {2, 4, 0, true}},
        {Event::Move, pointer, {10, 4, 1, true}},
        {Event::Move, pointer, {14, 4, 65535, true}},
        {Event::Move, pointer, {34, 4, 65535, true}},
        {Event::End, pointer, {46, 4, 65535, false}},
    };
    Canvas paper(48, 9), control(48, 9);
    Stroke pen(paper, {1}), hover(control, {1});
    for (const auto& event : trace) {
        auto dry = event.sample;
        dry.contact = false;
        require(hover.append(dry).empty() && !hover.active() && control.tile_count() == 0 &&
                control.alpha(dry.x, dry.y) == 0,
                "hover left a mark or started a stroke");

        // The core takes a Sample. Event tags here identify the expected transitions.
        const auto damage = pen.append(event.sample);
        if (event.event == Event::Move) {
            require(pen.active() && !damage.empty() &&
                    paper.alpha(event.sample.x, event.sample.y) == event.sample.pressure,
                    "contact missing before lift");
        } else {
            require(!pen.active() && damage.empty(), "zero pressure or lift drew ink");
        }
        if (event.event == Event::Begin)
            require(paper.tile_count() == 0, "zero pressure allocated ink");
    }
    require(paper.alpha(8, 4) == 0 && paper.alpha(40, 4) == 0, "line crossed a contact boundary");
    require(pen.cancel().empty() && paper.alpha(24, 4) == 65535, "lift lost the committed line");
}

constexpr std::array calibration{160u, 192u, 832u};

void trial() {
    PressureTrial t;
    using Result = PressureTrial::Result;
    const auto line = [&](std::initializer_list<unsigned> readings) {
        for (auto raw : readings) t.add(raw, true);
        return t.endLine();
    };
    const auto initial = t.candidate.points;
    require(line({0, 160, 160, 160, 160}) == Result::shortLine &&
            t.lines() == 0 && t.candidate.points == initial, "zero counted as a reading");
    require(line({0, 1024, 0, 1024, 1024, 1024, 1024}) == Result::lowRange &&
            t.lines() == 0 && t.candidate.points == initial,
            "binary input advanced calibration");
    require(line({160, 0, 10, 940, 180, 140}) == Result::next && t.candidate.points[0] == 160,
            "unexpected first median");
    const auto saved = t.candidate.points;
    t.add(0, false);
    require(line({500, 500, 500, 500, 500}) == Result::unavailable &&
            t.lines() == 1 && t.candidate.points == saved, "missing reading changed calibration");
    require(line({191, 191, 191, 191, 191}) == Result::lowRange &&
            t.lines() == 1 && t.candidate.points == saved, "gap of 31 accepted");
    require(line({192, 192, 0, 192, 192, 192}) == Result::next && t.lines() == 2,
            "gap of 32 rejected on retry");
    require(line({1, 850, 832, 810, 1024}) == Result::ready && t.lines() == 3 &&
            t.candidate.valid() && !t.candidate.fixed && t.candidate.points == calibration,
            "wrong final calibration");
}

void curve() {
    const PressureCurve tuned{calibration}, fixed{calibration, true}, invalid{{160, 191, 832}};
    require(tuned.valid() && !invalid.valid(), "curve spacing boundary");
    // Midpoints are the rounded means of the two neighbouring target values.
    require(tuned.apply(0) == 0 && tuned.apply(80) == 103 && tuned.apply(160) == 205 &&
            tuned.apply(176) == 359 && tuned.apply(192) == 512 && tuned.apply(512) == 717 &&
            tuned.apply(832) == 922 && tuned.apply(928) == 973 && tuned.apply(1024) == 1024,
            "wrong endpoint, knot or midpoint");
    unsigned previous = 0;
    for (unsigned raw = 0; raw <= 1024; ++raw) {
        const auto value = tuned.apply(raw);
        require(value >= previous && (raw == 0 || value > 0), "curve reversed or lost pressure");
        require(invalid.apply(raw) == raw, "invalid curve changed input");
        require(fixed.apply(raw) == (raw == 0 ? 0u : 1024u), "fixed pressure changed contact");
        previous = value;
    }
}

void cancel() {
    constexpr int width = 153, height = 77;
    Canvas canvas(width, height);
    Stroke pen(canvas, {2});
    pen.append({8, 7, 9000, true});
    pen.finish();
    require(canvas.alpha(8, 7) == 9000, "missing committed underpaint");
    const auto before = pixels(canvas, width, height);
    const auto tiles = canvas.tile_count();

    // Interrupt after one dab, after crossing into new tiles, and after retracing.
    constexpr Sample path[]{{8, 7, 32000, true}, {152, 76, 65535, true}, {8, 7, 65535, true}};
    const std::span<const Sample> samples(path);
    for (std::size_t n = 1; n <= samples.size(); ++n) {
        pen.append(samples.first(n));
        require(pen.active() && canvas.alpha(8, 7) > 9000, "underpaint never changed");
        if (n > 1)
            require(canvas.tile_count() > tiles && canvas.alpha(152, 76) == 65535,
                    "stroke did not reach the clipped corner");
        if (n == samples.size())
            require(canvas.alpha(8, 7) == 65535, "return path did not repaint the start");
        const auto preview = pixels(canvas, width, height);
        const auto area = pen.cancel();
        require(!pen.active() && pen.saved_tile_count() == 0 && canvas.tile_count() == tiles,
                "cancel retained contact, saved tiles or new tiles");
        require(area.left >= 0 && area.top >= 0 && area.right <= width && area.bottom <= height,
                "redraw outside canvas");
        std::size_t i = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x, ++i) {
                if (before[i] != preview[i])
                    require(x >= area.left && x < area.right && y >= area.top && y < area.bottom,
                            "redraw missed a changed pixel");
            }
        }
        require(pixels(canvas, width, height) == before, "cancel did not restore every pixel");
        require(pen.cancel().empty() && canvas.tile_count() == tiles &&
                pixels(canvas, width, height) == before, "second cancel changed the document");
    }
    pen.append({152, 7, 21000, true});
    require(canvas.alpha(80, 7) == 0 && canvas.alpha(152, 7) == 21000, "restart joined old path");
    pen.append({152, 7, 0, true});
    require(!pen.active() && pen.cancel().empty() && canvas.alpha(152, 7) == 21000,
            "cancel crossed a zero-pressure boundary");
}

void paper() {
    LayerModel doc(7, 3);
    constexpr auto base = LayerModel::paper_id;
    const auto lower = doc.selected_id();
    doc.selected_canvas().dab({1, 1, 10000, true}, 1);
    const auto upper = doc.create_layer();
    doc.selected_canvas().dab({5, 1, 65535, true}, 1);
    doc.set_opacity(upper, 30000);
    const auto lower_ink = pixels(doc.canvas(lower), 7, 3);
    const auto upper_ink = pixels(doc.canvas(upper), 7, 3);
    const auto check_ink = [&] {
        require(pixels(doc.canvas(lower), 7, 3) == lower_ink &&
                pixels(doc.canvas(upper), 7, 3) == upper_ink, "ink pixels changed");
    };
    const auto unchanged = [&] {
        require(doc.layer_count() == 3 && doc.selected_id() == upper, "layer count or selection");
        const auto sheet = doc.layer_at(0), first = doc.layer_at(1), last = doc.layer_at(2);
        require(sheet.id == base && sheet.visible && sheet.opacity == 65535, "paper changed");
        require(first.id == lower && first.visible && first.opacity == 65535 &&
                last.id == upper && last.visible && last.opacity == 30000, "ink attributes changed");
        require(doc.sample_gray(1, 1) == 55535 && doc.sample_gray(5, 1) == 35535 &&
                doc.sample_gray(3, 1) == 65535, "composite changed");
        check_ink();
    };
    unchanged();
    const auto reject = [&](const char* reason, auto operation) {
        try {
            operation();
        } catch (const std::invalid_argument&) {
            unchanged();
            return;
        }
        throw std::runtime_error(reason);
    };
    reject("selected paper", [&] { doc.select_layer(base); });
    reject("read paper as ink", [&] { (void)doc.canvas(base); });
    reject("hid paper", [&] { doc.set_visible(base, false); });
    reject("changed paper opacity", [&] { doc.set_opacity(base, 12345); });
    reject("moved paper", [&] { doc.move_layer(base, 1); });
    reject("moved ink under paper", [&] { doc.move_layer(upper, 0); });
    reject("deleted paper", [&] { doc.delete_layer(base); });

    doc.set_visible(lower, false);
    doc.set_visible(upper, false);
    check_ink();
    for (int y = 0; y < doc.height(); ++y)
        for (int x = 0; x < doc.width(); ++x)
            require(doc.sample_gray(x, y) == 65535, "paper is not uniformly white");
    doc.set_visible(upper, true);
    doc.set_visible(lower, true);
    unchanged();
}

void target() {
    constexpr Target live{17, 8, 3};
    constexpr auto high = std::uint64_t{1} << 63;
    // Neither swapping the operands nor drawing can make a blocked pair ready.
    const auto blocked = [](Target a, Target b, Verdict expected, const char* reason) {
        for (bool drawing : {false, true}) {
            require(check_proposal(a, b, drawing) == expected &&
                    check_proposal(b, a, drawing) == expected, reason);
        }
    };
    require(check_proposal(live, live, false) == Verdict::Ready &&
            check_proposal(live, live, true) == Verdict::Busy, "matching proposal");
    blocked(live, {17 + high, 8, 3}, Verdict::Stale, "document mismatch");
    blocked(live, {17, 7, 3}, Verdict::Stale, "adjacent revision");
    blocked(live, {17, 0, 3}, Verdict::Stale, "revision zero treated as a wildcard");
    blocked(live, {17, 8 + high, 3}, Verdict::Stale, "revision truncated");
    blocked(live, {17, 8, 3 + high}, Verdict::Stale, "layer mismatch");
    blocked(live, {0, 8, 3}, Verdict::Invalid, "missing document");
    blocked(live, {17, 8, LayerModel::paper_id}, Verdict::Invalid, "paper target");
    blocked({}, {}, Verdict::Invalid, "matching empty targets");

    LayerModel doc(5, 5);
    const Target pending{17, 0, doc.create_layer()};
    {
        Stroke pen(doc.selected_canvas(), {1});
        pen.append({2, 2, 40000, true});
        require(check_proposal(pending, pending, pen.active()) == Verdict::Busy,
                "matching proposal during a stroke");
        pen.cancel();
        require(check_proposal(pending, pending, pen.active()) == Verdict::Ready,
                "unchanged revision zero after cancel");
    }
    doc.delete_layer(pending.layer);
    const Target replacement{17, 0, doc.create_layer()};
    require(doc.layer_at(2).id == replacement.layer && replacement.layer != pending.layer,
            "replacement layer reused its predecessor's identity");
    blocked(replacement, pending, Verdict::Stale, "proposal survived layer replacement");
}

constexpr int width = 131, height = 21, row = 10;
constexpr Bounds sheet{0, 0, width, height};
constexpr std::uint32_t pen_id = 7;
using input::Action;

Snapshot read(const core::Document& doc) {
    return snapshot(doc.layers(), doc.target(), doc.undo_depth());
}

void underpaint(core::Document& doc) {
    const auto base = doc.target();
    expect(doc.ink(base, {Event::Begin, pen_id, {10, row, 10000, true}}, {2}).verdict,
           Verdict::Ready, "seed");
    require(doc.ink(base, {Event::End, pen_id, {}}).committed && doc.undo_depth() == 1,
            "missing seed history");
}

input::PointerInput packet(Action action, int x, std::optional<unsigned> pressure) {
    return {input::Source::Pen, pen_id, action, x, row, true,
            action == Action::Down || action == Action::Update, pressure, true};
}

void trial_preview() {
    core::Document doc(31, width, height);
    auto empty = read(doc);
    underpaint(doc);
    const auto before = read(doc);
    Canvas practice(width, height);
    brush::Dynamics brush;
    input::InputFilter filter(PressureCurve{calibration});
    auto hover = packet(Action::Down, 10, 1024);
    hover.contact = false;
    require(!filter.process(hover) && !filter.busy(), "hover captured");
    require(!filter.process(packet(Action::Down, 15, 0)) &&
            !filter.process(packet(Action::Update, 20, {})) && filter.busy(),
            "initial zero or missing value drew");
    const auto point = filter.process(packet(Action::Update, 40, 192));
    require(point && point->event == Event::Begin && point->sample.pressure == 32768 &&
            brush.map(point->sample).diameter() == 11, "calibrated point is not 11px / 32768");
    brush.dab(practice, point->sample);
    require(practice.alpha(40, row) == 32768 && practice.alpha(35, row) == 32768 &&
            practice.alpha(46, row) == 0, "practice footprint");
    require(filter.cancel().has_value() && !filter.busy(), "practice capture retained");
    auto fixed = packet(Action::Down, 80, {});
    fixed.pressure_expected = false;
    const auto fallback = filter.process(fixed);
    require(fallback && fallback->sample.pressure == 65535 &&
            brush.map(fallback->sample).diameter() == 19, "unreported pressure fallback");
    brush.dab(practice, fallback->sample);
    require(practice.alpha(80, row) == 65535 && filter.cancel().has_value(), "fixed practice dab");

    std::vector<std::uint16_t> frame(width * height);
    for (bool on : {true, true, false}) {
        const rendering::Preview overlay{on ? &practice : nullptr};
        const auto area = rendering::render(doc.layers(), {sheet, frame, width}, sheet, sheet, overlay);
        require(!area.empty() && before == read(doc), "preview changed artwork or history");
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const auto i = static_cast<std::size_t>(y * width + x);
                const auto ink = on ? practice.alpha(x, y) : 0u;
                const auto gray = (before.gray[i] * (65535u - ink) + 32767u) / 65535u;
                require(frame[i] == gray, "trial preview pixel mismatch");
            }
    }
    expect(doc.undo(doc.target()).verdict, Verdict::Ready, "undo after practice");
    empty.target.revision += 2;
    require(read(doc) == empty, "practice replaced seed history");
}

enum class Middle { Positive, Zero, Missing, DirectZero };

struct Trace {
    Snapshot after_gap;
    Snapshot before_lift;
    bool operator==(const Trace&) const = default;
};

// Only DirectZero supplies an explicit segment boundary, as a control.
Trace replay(Middle middle, bool notify, bool cancel_last) {
    core::Document doc(32, width, height);
    auto empty = read(doc);
    underpaint(doc);
    auto before = read(doc);
    const auto base = before.target;
    desktop::Workspace ui({1920, 1200, 144}, true);
    require(ui.set_target(base), "select canvas");
    const auto layout = ui.layout();
    const auto focus = ui.focus();
    const auto tool = ui.tool();
    auto frame = before.gray;
    const auto refresh = [&](Bounds dirty) {
        (void)rendering::render(doc.layers(), {sheet, frame, width}, dirty, sheet);
        require(frame == read(doc).gray, "partial redraw differs from live document");
    };
    const auto deliver = [&](InkEvent event) {
        require(ui.route(event), "owner event dropped by desktop");
        const auto result = doc.ink(ui.target(), event, {2, 1});
        expect(result.verdict, Verdict::Ready, "owner ink");
        require(result.committed == (event.event == Event::End), "incorrect commit boundary");
        refresh(result.damage);
    };
    input::InputFilter filter;
    const auto point = [&](Action action, int x, unsigned pressure, Event kind) {
        const auto e = filter.process(packet(action, x, pressure));
        require(e && e->pointer == pen_id && e->event == kind, "missing or reordered event");
        if (kind == Event::Begin || kind == Event::Move)
            require(e->sample.x == x && e->sample.y == row && e->sample.contact &&
                    e->sample.pressure == (pressure == 512 ? 32768 : 65535), "changed sample");
        deliver(*e);
    };
    point(Action::Down, 10, 512, Event::Begin);
    const auto started = read(doc);
    const auto boundary = [&] { deliver({Event::Move, pen_id, {30, row, 0, true}}); };
    if (middle == Middle::DirectZero) {
        boundary();
    } else if (middle == Middle::Positive) {
        point(Action::Update, 30, 512, Event::Move);
    } else {
        const auto raw = middle == Middle::Zero ? std::optional{0u} : std::nullopt;
        if (auto e = filter.process(packet(Action::Update, 30, raw))) deliver(*e);
    }
    const auto paused = read(doc);
    require(middle == Middle::Positive || started == paused, "gap sample itself deposited ink");
    if (notify) ui.result_arrived();
    auto other = packet(Action::Down, 80, 1024);
    ++other.pointer;
    require(!filter.process(other), "foreign pen took over");
    other.action = Action::Cancel;
    require(!filter.process(other), "foreign cancel reached ink");
    other = packet(Action::Down, 90, 1024);
    other.source = input::Source::PromotedMouse;
    require(!filter.process(other), "duplicate mouse event");
    require(!ui.route({Event::Cancel, pen_id + 1, {}}) && filter.busy() &&
            ui.owner() == pen_id && ui.focus() == focus && ui.tool() == tool &&
            ui.layout() == layout && ui.target() == base && ui.unread() == notify,
            "capture, focus, layout or target changed");
    expect(doc.check(base), Verdict::Busy, "contact gap");
    expect(doc.create_layer(base), Verdict::Busy, "create layer during contact");
    expect(doc.undo(base).verdict, Verdict::Busy, "undo during contact");
    require(read(doc) == paused && paused.target == base && paused.undo == before.undo,
            "interruption changed provisional ink or history");
    point(Action::Update, 50, 512, Event::Move);
    const auto after_gap = read(doc);
    const auto& canvas = doc.layers().canvas(base.layer);
    require(canvas.alpha(10, row) > 32768 && canvas.alpha(50, row) == 32768,
            "missing live ink around midpoint");
    if (middle == Middle::DirectZero) {
        require(canvas.alpha(30, row) == 0, "direct zero bridged the gap");
        const auto first = canvas.alpha(10, row);
        boundary();
        point(Action::Update, 10, 512, Event::Move);
        require(canvas.alpha(10, row) > first && canvas.alpha(30, row) == 0,
                "second segment lost or interpolated");
        boundary();
    } else if (middle == Middle::Positive) {
        require(canvas.alpha(30, row) == 32768, "positive control left a gap");
    }
    point(Action::Update, 130, 1024, Event::Move);
    require(canvas.alpha(130, row) == 65535 && canvas.tile_count() > before.layers.back().tiles,
            "new edge tile missing");
    const auto live = read(doc);
    point(cancel_last ? Action::Cancel : Action::Up, 130, 0, cancel_last ? Event::Cancel : Event::End);
    require(!filter.busy() && !ui.drawing() && !doc.drawing(), "capture not released");
    if (!cancel_last) {
        auto committed = live;
        committed.target.revision = base.revision + 1;
        committed.undo = before.undo + 1;
        require(read(doc) == committed, "end changed pixels or split history");
        const auto undo = doc.undo(doc.target());
        require(undo.committed, "undo of whole stroke failed");
        refresh(undo.damage);
        before.target.revision += 2;
    }
    require(read(doc) == before && doc.undo_layer() == base.layer, "incomplete stroke reversal");
    expect(doc.undo(doc.target()).verdict, Verdict::Ready, "undo seed");
    empty.target.revision = before.target.revision + 1;
    require(read(doc) == empty, "wrong previous undo");
    return {after_gap, live};
}

void routed_ink() {
    const auto control = replay(Middle::Positive, false, false);
    for (auto middle : {Middle::Positive, Middle::Zero, Middle::Missing}) {
        const auto live = replay(middle, true, false);
        require(replay(middle, false, true) == live, "notification changed live ink");
        if (middle == Middle::Positive) require(live == control, "notified replay differs");
    }
}

void segmented_ink() {
    require(replay(Middle::DirectZero, true, true) == replay(Middle::DirectZero, false, false),
            "segmented preview differs before cancel and end");
}

void gap_check(Middle middle) {
    const auto expected = replay(Middle::DirectZero, false, true).after_gap.layers.back().alpha;
    const auto actual = replay(middle, false, true).after_gap.layers.back().alpha;
    const auto continuous = replay(Middle::Positive, false, true).after_gap.layers.back().alpha;
    require(continuous != expected, "continuous control failed to connect");
    std::size_t differences = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) differences += expected[i] != actual[i];
    if (differences)
        throw std::runtime_error("alpha(30,10) expected 0, got " +
            std::to_string(actual[row * width + 30]) + ", differing pixels=" +
            std::to_string(differences) + (actual == continuous ? ", matches continuous stroke" : ""));
}

void stale_ink() {
    core::Document doc(33, width, height);
    const auto old = doc.target();
    underpaint(doc);
    expect(doc.undo(doc.target()).verdict, Verdict::Ready, "undo before stale replay");
    const auto live = read(doc);
    require(live.target.revision == old.revision + 2, "undo reused seed revision");
    const auto reject = [&](Target t, Verdict why) {
        expect(doc.check(t), why, "check stale ink");
        expect(doc.ink(t, {Event::Begin, pen_id, {10, row, 65535, true}}).verdict, why, "begin");
        expect(doc.create_layer(t), why, "create");
        require(!doc.drawing() && read(doc) == live, "old command edited current document");
    };
    reject(old, Verdict::Stale);
    reject({34, live.target.revision, old.layer}, Verdict::Stale);
    reject({33, live.target.revision, old.layer + 1}, Verdict::Stale);
    reject({0, live.target.revision, old.layer}, Verdict::Invalid);
    reject({33, live.target.revision, 0}, Verdict::Invalid);
}
} // namespace

bool run_regressions(std::ostream& report) {
    constexpr Case cases[]{{"INK", ink}, {"TRIAL", trial}, {"CURVE", curve},
                           {"CANCEL", cancel}, {"PAPER", paper}, {"TARGET", target},
                           {"Q1 TRIAL_PREVIEW", trial_preview}, {"Q2 ROUTED_INK", routed_ink},
                           {"Q3 SEGMENTS", segmented_ink}, {"Q4 STALE_INK", stale_ink}};
    return run_cases(report, cases);
}

namespace {
template<class T>
void same(const char* field, T actual, T expected) {
    if (actual != expected)
        throw std::runtime_error(std::string(field) + " expected " +
            std::to_string(static_cast<std::uint64_t>(expected)) + ", got " +
            std::to_string(static_cast<std::uint64_t>(actual)));
}

void check_pixels(const char* field, const std::vector<std::uint16_t>& actual,
                  const std::vector<std::uint16_t>& expected) {
    same("pixel count", actual.size(), expected.size());
    const auto mismatch = std::mismatch(actual.begin(), actual.end(), expected.begin());
    if (mismatch.first != actual.end()) same(field, *mismatch.first, *mismatch.second);
}
} // namespace

void expect(const Snapshot& actual, const Snapshot& expected) {
    same("document", actual.target.document, expected.target.document);
    same("revision", actual.target.revision, expected.target.revision);
    same("selection", actual.target.layer, expected.target.layer);
    same("undo depth", actual.undo, expected.undo);
    same("layers", actual.layers.size(), expected.layers.size());
    for (std::size_t i = 0; i < actual.layers.size(); ++i) {
        const auto& a = actual.layers[i];
        const auto& e = expected.layers[i];
        same("layer order", a.id, e.id);
        same("visibility", a.visible, e.visible);
        same("opacity", a.opacity, e.opacity);
        same("tiles", a.tiles, e.tiles);
        check_pixels("layer alpha", a.alpha, e.alpha);
    }
    check_pixels("composite", actual.gray, expected.gray);
}

namespace {
namespace ordering {
using desktop::Control;
using desktop::Phase;
using Command = desktop::Action;
constexpr int w = 69, h = 7;
constexpr Bounds area{0, 0, w, h};
constexpr Sample seed{5, 3, 16384, true};
constexpr core::Dab edit{5, 3, 2, 42000};
constexpr std::uint64_t document_id = 71;
constexpr std::uint64_t job = 1;

const char* phase_name(Phase phase) {
    switch (phase) {
    case Phase::Running: return "Running";
    case Phase::Ready: return "Ready";
    case Phase::Cancelled: return "Cancelled";
    case Phase::Applied: return "Applied";
    default: return "Unexpected";
    }
}

// Reference history has no tile backups or inverse commands. Repaint the
// remaining positive paths from scratch, keeping the active path separate.
struct Change {
    bool proposal;
    std::vector<Sample> path;
};

struct Reference {
    std::vector<Change> past{{false, {seed}}};
    std::size_t redo{};
    std::uint64_t revision{1};
    bool down{}, comparing{}, unread{};
    Phase phase{Phase::Running};
    std::vector<Sample> path;

    Verdict gate() const {
        if (revision != 1) return Verdict::Stale;
        return down ? Verdict::Busy : Verdict::Ready;
    }

    void commit(Change change) {
        past.push_back(std::move(change));
        ++revision;
        redo = 0;
    }

    Snapshot paint(std::uint64_t document) const {
        LayerModel model(w, h);
        const auto base = model.selected_id();
        for (const auto& change : past) {
            if (change.proposal) {
                model.create_layer();
                model.selected_canvas().dab({edit.x, edit.y, edit.alpha, true}, edit.radius);
                model.select_layer(base);
            } else {
                draw_stroke(model.selected_canvas(), {}, change.path);
            }
        }
        if (!path.empty()) draw_stroke(model.selected_canvas(), {}, path);
        return snapshot(model, {document, revision, base}, past.size());
    }
};

struct Replay {
    core::Document doc{document_id, w, h};
    desktop::Workspace ui;
    Reference ref;
    std::optional<core::Proposal> candidate;
    std::vector<std::uint16_t> frame = std::vector<std::uint16_t>(w * h, 65535);
    std::vector<std::uint16_t> preview;

    void consume(core::Result result, Verdict verdict, bool commit) {
        expect(result.verdict, verdict, "document command");
        same("commit", result.committed, commit);
        if (verdict != Verdict::Ready) same("empty damage", result.damage.empty(), true);
        (void)rendering::render(doc.layers(), {area, frame, w}, result.damage, area);
        if (commit) {
            same("sync target", ui.set_target(doc.target()), true);
            ui.set_history(doc.undo_depth() != 0, doc.redo_depth() != 0);
        }
    }

    Replay() {
        const auto start = doc.target();
        consume(doc.ink(start, {Event::Begin, pen_id, seed}), Verdict::Ready, false);
        consume(doc.ink(start, {Event::End, pen_id, {}}), Verdict::Ready, true);
        const auto source = doc.target();
        same("assistant", ui.activate(Control::Assistant), Command::Handled);
        same("prepare", ui.prepare({job, source, desktop::Purpose::Edit, u8"offline",
             u8"fixture", desktop::Rect{0, 0, w, h}}, w, h), true);
        same("consent", ui.activate(Control::Scope), Command::Handled);
        same("dispatch", ui.activate(Control::Send), Command::Send);
        // A detached, validated reply. The job is still running until F.
        candidate = doc.validate_proposal(source, area, std::array{edit});
        same("validated", candidate.has_value(), true);
    }

    void pointer(char op) {
        InkEvent event{Event::Move, pen_id, {15, 3, 0, true}};
        switch (op) {
        case 'D': event.event = Event::Begin; break;
        case 'L': event.sample = {5, 3, 32768, true}; break;
        case 'R': event.sample = {25, 3, 32768, true}; break;
        case 'T': event.sample = {68, 3, 65535, true}; break;
        case 'Z': break;
        case 'B': ++event.pointer; break;
        case 'N': ++event.pointer; event.event = Event::Cancel; break;
        case 'E': event = {Event::End, pen_id, {}}; break;
        case 'C': event = {Event::Cancel, pen_id, {}}; break;
        case 'K': {
            const auto lost = ui.capture_lost();
            same("capture loss", lost.has_value(), ref.down);
            if (!lost) return;
            same("lost event", lost->event, Event::Cancel);
            same("lost owner", lost->pointer == pen_id, true);
            event = *lost;
            break;
        }
        default: throw std::logic_error("unknown pen event");
        }
        if (op != 'K') {
            const bool route = op == 'D' ? !ref.down : ref.down && op != 'B' && op != 'N';
            same("route", ui.route(event), route);
            if (!route) return;
        }
        const bool commit = op == 'E' && !ref.path.empty();
        if (op == 'D') {
            ref.down = true;
            ref.comparing = false;
        } else if (op == 'E' || op == 'C' || op == 'K') {
            if (commit) ref.commit({false, ref.path});
            ref.path.clear();
            ref.down = false;
        } else if (op != 'Z' || !ref.path.empty()) {
            ref.path.push_back(event.sample);
        }
        consume(doc.ink(ui.target(), event), Verdict::Ready, commit);
    }

    void undo() {
        const auto verdict = ref.down ? Verdict::Busy :
            ref.past.empty() ? Verdict::Invalid : Verdict::Ready;
        const bool allowed = verdict == Verdict::Ready;
        same("undo action", ui.key(desktop::Key::Undo), allowed ? Command::Undo : Command::Ignored);
        // Probe the writer independently even when the shortcut was disabled.
        consume(doc.undo(ui.target()), verdict, allowed);
        if (allowed) {
            ref.past.pop_back();
            ++ref.revision;
            ++ref.redo;
            ref.comparing = false;
        }
    }

    void step(char op) {
        const bool ready = ref.phase == Phase::Ready;
        const bool running = ref.phase == Phase::Running;
        switch (op) {
        case 'F': {
            const auto focus = ui.focus();
            same("completion", ui.report(job, desktop::Report::Ready), running);
            same("focus on arrival", ui.focus(), focus);
            if (running) {
                ref.unread = true;
                ref.phase = Phase::Ready;
            }
            break;
        }
        case 'X': {
            const bool cancel = !ref.down && (running || ready);
            same("cancel job", ui.activate(Control::Cancel), cancel ? Command::Cancel : Command::Ignored);
            if (cancel) {
                ref.phase = Phase::Cancelled;
                ref.comparing = ref.unread = false;
            }
            break;
        }
        case 'V': {
            const bool view = ready && !ref.down;
            same("compare", ui.activate(Control::Compare), view ? Command::Compare : Command::Ignored);
            if (view) {
                ref.comparing = !ref.comparing;
                ref.unread = false;
                if (ref.comparing) {
                    preview = frame;
                    (void)rendering::render(doc.layers(), {area, preview, w}, area, area,
                                            {&candidate->ink()});
                }
            }
            break;
        }
        case 'A': {
            const bool apply = ready && ref.comparing && ref.gate() == Verdict::Ready;
            same("accept", ui.activate(Control::Accept), apply ? Command::Accept : Command::Ignored);
            if (apply) {
                consume(doc.accept(*candidate), Verdict::Ready, true);
                check_pixels("accepted preview", frame, preview);
                same("applied", ui.report(job, desktop::Report::Applied), true);
                ref.commit({true, {}});
                ref.phase = Phase::Applied;
                ref.comparing = ref.unread = false;
            } else if (ready && ref.gate() != Verdict::Ready) {
                // A delayed writer must independently reject stale or busy work.
                consume(doc.accept(*candidate), ref.gate(), false);
            }
            break;
        }
        case 'U': undo(); break;
        default: pointer(op); break;
        }
    }

    Snapshot verify() const {
        auto expected = ref.paint(document_id);
        expect(read(doc), expected);
        same("workspace target", ui.target() == expected.target, true);
        same("owner", ui.owner().has_value(), ref.down);
        if (ref.down) {
            same("owner retained", ui.owner() == pen_id, true);
            same("drawing focus", ui.focus(), Control::Canvas);
        }
        same("contact", doc.drawing(), ref.down);
        same("job phase", ui.phase(), ref.phase);
        same("comparison", ui.comparing(), ref.comparing);
        same("notification", ui.unread(), ref.unread);
        expect(doc.check(candidate->target()), ref.gate(), "proposal gate");
        same("redo depth", doc.redo_depth(), ref.redo);
        same("undo present", doc.undo_layer().has_value(), !ref.past.empty());
        if (!ref.past.empty())
            same("undo layer", *doc.undo_layer(), ref.past.back().proposal ?
                 expected.layers.back().id : expected.target.layer);
        check_pixels("dirty redraw", frame, expected.gray);
        return expected;
    }
};
} // namespace ordering
} // namespace

bool valid_order(std::string_view order) noexcept {
    return !order.empty() && order.size() <= 64 &&
           order.find_first_not_of("DLRTZBNECKFXVAU") == std::string_view::npos;
}

bool replay_order(std::string_view order, std::ostream& report, bool verbose, const OrderCheck& check) {
    if (!valid_order(order)) {
        report << "FAIL invalid order (1..64 events from DLRTZBNECKFXVAU)\n";
        return false;
    }
    std::size_t step = 0;
    try {
        ordering::Replay run;
        run.verify();
        for (char op : order) {
            ++step;
            run.step(op);
            const auto expected = run.verify();
            const auto gate = run.ref.gate();
            if (check) check({op, expected, run.ref.down, run.ref.redo, gate});
            if (verbose) {
                const auto& doc = run.doc;
                report << "step=" << step << " event=" << op << " contact=" << doc.drawing()
                       << " revision=" << doc.target().revision << " undo=" << doc.undo_depth()
                       << " redo=" << doc.redo_depth() << " layers=" << doc.layers().layer_count()
                       << " phase=" << ordering::phase_name(run.ui.phase())
                       << " target=" << (gate == Verdict::Stale ? "Stale" :
                                         gate == Verdict::Busy ? "Busy" : "Ready")
                       << " comparing=" << run.ui.comparing() << '\n';
            }
        }
        if (verbose) report << "PASS order=" << order << '\n';
        return true;
    } catch (const std::exception& error) {
        report << "FAIL order=" << order << " step=" << step;
        if (step) report << " event=" << order[step - 1];
        report << " - " << error.what() << '\n';
        return false;
    }
}

bool run_cases(std::ostream& report, std::span<const Case> cases) {
    bool passed = true;
    for (const auto& test : cases) {
        try {
            test.run();
            report << "PASS " << test.name << '\n';
        } catch (const std::exception& error) {
            report << "FAIL " << test.name << " - " << error.what() << '\n';
            passed = false;
        }
    }
    return passed;
}

namespace {
namespace live {
namespace ai = integration;
using desktop::Control;
using Command = desktop::Action;
constexpr Brush nib{2, 1};
constexpr Sample seed{10, row, 10000, true};

// Only the small fixture is read back in full. The screen persists between
// operations so that a missing damage rectangle leaves observable old pixels.
struct Sheet {
    ai::Session session{32, width, height, {{1920, 1200, 144}, true, nib, {calibration}}};
    const core::Document& doc = session.document();
    const desktop::Workspace& ui = session.workspace();
    std::vector<std::uint16_t> screen = std::vector<std::uint16_t>(width * height, 65535);

    Sheet() {
        require(session.activate(Control::Assistant) == Command::Handled, "open assistant");
        point(Event::Begin, seed);
        point(Event::End);
        require(doc.layers().canvas(doc.target().layer).alpha(seed.x, row) == seed.pressure,
                "mapped seed was moved or calibrated again");
    }

    void redraw(Bounds dirty) {
        (void)session.render({sheet, screen, width}, dirty, sheet);
        if (!ui.comparing()) check_pixels("live redraw", screen, read(doc).gray);
    }

    void apply(core::Result result, bool committed, Verdict verdict = Verdict::Ready) {
        expect(result.verdict, verdict, "live operation");
        same("committed", result.committed, committed);
        require(!result.history_limit_exceeded && ui.target() == doc.target() &&
                ui.drawing() == doc.drawing(), "live history or capture out of sync");
        redraw(result.damage);
    }

    void point(Event kind, Sample sample = {}, Brush brush = nib) {
        apply(session.mapped_ink({kind, pen_id, sample}, brush), kind == Event::End);
        const bool held = kind == Event::Begin || kind == Event::Move;
        require(held ? ui.owner() == pen_id : !ui.owner(), "mapped owner");
    }

    void verify(const Snapshot& expected, std::size_t redo) const {
        expect(read(doc), expected);
        same("redo depth", doc.redo_depth(), redo);
        require(ui.target() == expected.target && !doc.drawing() && !ui.owner() &&
                !ui.comparing() && !doc.pending_bytes(), "target, comparison or contact retained");
    }
};

// Compare 1:1 client input and a host converting a zoomed and panned view.
// A missing notification is distinct from a packet with a missing field.
void mapped_gap(std::optional<input::InputStatus> signal) {
    using Status = input::InputStatus;
    const bool split = signal == Status::ZeroPressure || signal == Status::MissingPressure;
    const auto reference = replay(split ? Middle::DirectZero : Middle::Positive, false, true).after_gap;
    const rendering::Viewport view{2, 144, {11, -7}};
    for (bool mapped : {false, true}) for (bool cancel : {false, true}) {
        Sheet f;
        auto original = read(f.doc);
        input::InputFilter filter(PressureCurve{calibration});
        const auto send = [&](input::PointerInput p, Status expected) {
            const bool commit = p.action == Action::Up;
            if (!mapped) {
                p.x += f.ui.layout().canvas().x;
                p.y += f.ui.layout().canvas().y;
                const auto result = f.session.pointer(p);
                same("raw event", result.has_value(), expected != Status::Ignored);
                if (result) f.apply(*result, commit);
                return;
            }
            const auto cell = view.pixel_at({3.0 * p.x + 12.5, 3.0 * p.y - 5.5}, f.doc.layers());
            require(cell && cell->x == p.x && cell->y == p.y, "transformed pen position");
            p.x = cell->x;
            p.y = cell->y;
            const auto result = filter.process_detailed(p);
            same("pressure status", result.status, expected);
            same("filtered event", result.ink.has_value(), expected != Status::Ignored);
            if (result.ink) f.apply(f.session.mapped_ink(*result.ink, nib), commit);
            if (result.completion) require(filter.complete(result.completion), "filter completion");
        };
        send(packet(Action::Down, 10, 192), Status::Accepted);
        const auto left = read(f.doc);
        if (signal) {
            auto p = packet(Action::Update, 30, 0);
            if (signal == Status::MissingPressure) p.pressure.reset();
            if (signal == Status::Ignored) ++p.pointer;
            send(p, *signal);
        }
        expect(read(f.doc), left);
        require(f.ui.owner() == pen_id && (!mapped || filter.busy()), "gap released contact");
        send(packet(Action::Update, 50, 192), Status::Accepted);
        expect(read(f.doc), reference);
        send(packet(cancel ? Action::Cancel : Action::Up, 50, 0), Status::Accepted);
        require(!filter.busy(), "filter retained contact");
        if (!cancel) {
            f.apply(f.session.undo(), true);
            original.target.revision += 2;
        }
        f.verify(original, cancel ? 0 : 1);
    }
}

void mapped_stroke(bool erase) {
    Sheet f;
    auto& s = f.session;
    auto original = read(f.doc);
    const auto base = original.target;
    f.apply(s.mapped_ink({Event::Begin, pen_id, {10, row, 65535, false}}, nib),
            false, Verdict::Invalid);
    f.apply(s.mapped_ink({Event::Begin, pen_id, seed}, {0}), false, Verdict::Invalid);
    f.verify(original, 0);
    constexpr Sample dry{5, row, 0, true};
    f.point(Event::Begin, dry);
    f.apply(s.mapped_ink({Event::End, pen_id, {}}, {}), false);
    f.verify(original, 0);
    auto raw = packet(Action::Down, 10, 512);
    raw.x += f.ui.layout().canvas().x;
    raw.y += f.ui.layout().canvas().y;
    f.apply(s.pointer(raw).value(), false);
    f.apply(s.mapped_ink({Event::Cancel, pen_id, {}}, {}), false, Verdict::Busy);
    f.apply(s.capture_lost().value(), false);
    f.verify(original, 0);
    const Brush tool{3, 1, erase};
    // Revisit an existing tile after each break. The last point is carried
    // by End itself. Only Begin chooses the tool, even for erasing.
    constexpr Sample path[]{{10, row, 12345, true}, {30, row, 0, true},
                            {74, row, 1, true}, {-1, row, 65535, true},
                            {10, row, 32768, true}, {75, row, 0, true},
                            {130, row, 45678, true}};
    for (const char finish : {'C', 'K', 'E'}) {
        LayerModel control(width, height);
        draw_stroke(control.selected_canvas(), nib, std::array{seed});
        Stroke stroke(control.selected_canvas(), tool);
        for (std::size_t i = 0; i < std::size(path); ++i) {
            const bool last = i + 1 == std::size(path);
            if (last && finish != 'E') break;
            const auto event = i == 0 ? Event::Begin : last ? Event::End : Event::Move;
            f.point(event, path[i], i ? Brush{} : tool);
            stroke.append(path[i]);
            auto target = base;
            if (last) ++target.revision;
            expect(read(f.doc), snapshot(control, target, last ? 2 : 1));
            if (i == 1) {
                for (auto other : {Event::Begin, Event::Move, Event::Cancel, Event::End})
                    f.apply(s.mapped_ink({other, pen_id + 1, seed}, nib), false, Verdict::Invalid);
                require(f.ui.owner() == pen_id && !s.pointer(raw),
                        "foreign input acquired mapped contact");
                expect(read(f.doc), snapshot(control, base, 1));
            }
        }
        if (finish == 'C') f.point(Event::Cancel);
        if (finish == 'K') f.apply(s.capture_lost().value(), false);
        require(!s.capture_lost(), "duplicate capture loss");
        if (finish == 'E') {
            auto drawn = read(f.doc);
            f.apply(s.undo(), true);
            original.target.revision += 2;
            f.verify(original, 1);
            f.apply(s.redo(), true);
            drawn.target.revision += 2;
            f.verify(drawn, 0);
        } else f.verify(original, 0);
    }
}

ai::Scope edit_scope(const ai::Session& s, Bounds area = sheet) {
    return {s.document().target(), ai::Kind::Edit, "offline", "fixture", area};
}

ai::Request submit(ai::Session& s, Bounds area = sheet) {
    const auto id = s.prepare(edit_scope(s, area));
    require(id && s.present(id) && s.activate(Control::Scope) == Command::Handled &&
            s.activate(Control::Send) == Command::Send, "confirm edit scope");
    const auto shown = s.workspace().scope().value();
    require(shown.target == s.document().target() && shown.request == id &&
            shown.region == desktop::Rect{area.left, area.top, area.right - area.left,
                                          area.bottom - area.top}, "displayed selection changed");
    require(!s.dispatch(id, ai::Consent::None), "missing consent");
    auto job = s.dispatch(id, ai::Consent::Granted);
    require(job && job->id == id && job->scope.target == shown.target &&
            job->scope.region && job->scope.region->left == area.left &&
            job->scope.region->top == area.top && job->scope.region->right == area.right &&
            job->scope.region->bottom == area.bottom && !s.dispatch(id, ai::Consent::Granted) &&
            s.proposals().phase() == ai::Phase::Pending, "single dispatch");
    return std::move(*job);
}

void input_mix(bool same_number, Action action, unsigned pressure) {
    const auto continuous = replay(Middle::Positive, false, true).after_gap;
    for (bool cancel : {false, true}) {
        Sheet f;
        auto& s = f.session;
        auto original = read(f.doc);
        const auto job = submit(s);
        f.point(Event::Begin, {10, row, 32768, true});
        const auto active = read(f.doc);
        auto raw = packet(action, 80, pressure);
        raw.x += f.ui.layout().canvas().x;
        raw.y = f.ui.layout().canvas().y + 3;
        if (!same_number) ++raw.pointer;
        const auto result = s.pointer(raw); // No Down on this input stream.
        if (f.ui.owner() != pen_id) {
            const bool restored = read(f.doc) == original && !f.doc.redo_depth();
            throw std::runtime_error(restored ? "lost owner and rolled back before mapped release"
                                              : "lost owner with unexpected document changes");
        }
        require(!result && f.doc.drawing() && !f.doc.redo_depth(), "unowned packet processed");
        expect(read(f.doc), active);
        f.apply(s.accept(job.id), false, Verdict::Busy);
        f.point(Event::Move, {50, row, 32768, true});
        expect(read(f.doc), continuous);
        f.point(cancel ? Event::Cancel : Event::End);
        if (!cancel) {
            f.apply(s.undo(), true);
            original.target.revision += 2;
        }
        f.verify(original, cancel ? 0 : 1);
        require(s.cancel(job.id), "cannot close pending job");
        f.point(Event::Begin, seed);
        f.point(Event::Cancel);
        f.verify(original, cancel ? 0 : 1);
    }
}

// A radius-one proposal over untouched paper, away from all the manual ink.
const ai::Edit answer{{{90, row, 1, 42000}}};

void deliver(Sheet& f, const ai::Request& job) {
    const auto before = read(f.doc);
    const auto redo = f.doc.redo_depth();
    const auto focus = f.ui.focus();
    const auto owner = f.ui.owner();
    const auto layout = f.ui.layout();
    const auto source = job.scope.target;
    auto& s = f.session;
    for (const auto wrong : {Target{source.document + 1, source.revision, source.layer},
                             Target{source.document, source.revision + 1, source.layer},
                             Target{source.document, source.revision, source.layer + 1}})
        require(!s.receive(job.id, wrong, answer), "reply rebound to another target");
    require(!f.ui.unread() && s.receive(job.id, source, answer) && !s.receive(job.id, source, answer)
            && f.ui.unread() && f.ui.focus() == focus && f.ui.owner() == owner &&
            f.ui.layout() == layout && f.ui.target() == before.target && !f.ui.comparing() &&
            f.ui.phase() == desktop::Phase::Ready && s.proposals().phase() == ai::Phase::Received,
            "delivery changed focus, capture, target or proposal");
    expect(read(f.doc), before);
    same("redo after arrival", f.doc.redo_depth(), redo);
}

void compare(Sheet& f) {
    const auto before = read(f.doc);
    require(f.session.key(desktop::Key::Compare) == Command::Compare && f.ui.comparing(),
            "comparison unavailable");
    f.redraw(f.session.take_preview_damage());
    auto expected = before.gray;
    for (int offset : {-width, -1, 0, 1, width})
        expected.at(static_cast<std::size_t>(row * width + 90 + offset)) = 65535 - 42000;
    check_pixels("compared screen", f.screen, expected);
    expect(read(f.doc), before);
}

void waiting(bool cancel, std::size_t arrival) {
    Sheet f;
    auto& s = f.session;
    auto original = read(f.doc);
    const auto job = submit(s);
    const auto base = job.scope.target;
    constexpr Sample path[]{{10, row, 0, true}, {10, row, 29999, true},
                            {30, row, 0, true}, {50, row, 32768, true}};
    LayerModel control(width, height);
    draw_stroke(control.selected_canvas(), nib, std::array{seed});
    Stroke pen(control.selected_canvas(), nib);
    for (std::size_t i = 0; i < std::size(path); ++i) {
        f.point(i ? Event::Move : Event::Begin, path[i]);
        pen.append(path[i]);
        if (arrival == i) deliver(f, job);
        expect(s.status(), Verdict::Busy, "pending edit during mapped contact");
        f.apply(s.accept(job.id), false, Verdict::Busy);
        f.apply(s.undo(), false, Verdict::Busy);
        f.apply(s.redo(), false, Verdict::Busy);
        expect(s.set_visible(base, false), Verdict::Busy, "hide during contact");
        expect(s.set_opacity(base, 0), Verdict::Busy, "fade during contact");
        require(!s.preview(job.id) && s.activate(Control::Accept) == Command::Ignored &&
                f.ui.owner() == pen_id && f.ui.focus() == Control::Canvas, "busy review");
        expect(read(f.doc), snapshot(control, base, 1));
    }
    f.point(cancel ? Event::Cancel : Event::End);
    check_pixels("detached request", job.alpha, original.layers.back().alpha);
    if (arrival == std::size(path)) deliver(f, job);
    if (cancel) {
        f.verify(original, 0);
        expect(s.status(), Verdict::Ready, "after cancel");
        f.apply(s.accept(job.id), false, Verdict::Invalid);
        compare(f);
        f.point(Event::Begin, path[0]); // No ink, but the overlay must disappear.
        require(!f.ui.comparing(), "contact retained comparison");
        f.point(Event::Cancel);
        f.apply(s.accept(job.id), false, Verdict::Invalid);
        require(s.activate(Control::Accept) == Command::Ignored, "old review still active");
        f.verify(original, 0);
    } else {
        auto drawn = snapshot(control, base, 2);
        ++drawn.target.revision;
        f.verify(drawn, 0);
        for (std::size_t step = 0; step < 3; ++step) {
            if (step && arrival == std::size(path) + step) deliver(f, job);
            expect(s.status(), Verdict::Stale, "old scope after edit");
            if (arrival <= std::size(path) + step) {
                compare(f);
                require(s.activate(Control::Accept) == Command::Ignored, "stale accept enabled");
            }
            f.apply(s.accept(job.id), false, Verdict::Stale);
            if (!step) {
                f.apply(s.undo(), true);
                original.target.revision += 2;
                f.verify(original, 1);
            } else if (step == 1) {
                f.apply(s.redo(), true);
                drawn.target.revision += 2;
                f.verify(drawn, 0);
            }
        }
        original = drawn;
    }
    require(s.reject(job.id) && !s.receive(job.id, base, answer), "rejected reply revived");
    f.redraw(s.take_preview_damage());
    f.verify(original, 0);
}

void arrivals() {
    // Initial dry contact, left mark, gap, right mark, release, Undo, Redo.
    for (bool cancel : {false, true}) for (std::size_t at = 0; at < (cancel ? 5u : 7u); ++at) {
        try {
            waiting(cancel, at);
        } catch (const std::exception& e) {
            throw std::runtime_error("arrival=" + std::to_string(at) +
                                     (cancel ? " cancel " : " end ") + e.what());
        }
    }
}

void interrupted_review() {
    // No desktop gate here. A cancelled contact leaves the version equal,
    // so the session itself must invalidate the earlier review.
    Sheet f;
    auto& s = f.session;
    auto original = read(f.doc);
    const auto id = s.prepare(edit_scope(s));
    require(id && s.dispatch(id, ai::Consent::Granted) &&
            s.receive(id, original.target, answer) && s.preview(id), "direct preview");
    f.point(Event::Begin, seed);
    f.apply(s.accept(id), false, Verdict::Busy);
    f.point(Event::Cancel);
    f.apply(s.accept(id), false, Verdict::Invalid);
    f.verify(original, 0);
    require(s.preview(id), "direct review could not resume");
    f.apply(s.accept(id), true);
    f.apply(s.undo(), true);
    original.target.revision += 2;
    f.verify(original, 1);
}

void stale_selection() {
    Sheet f;
    auto& s = f.session;
    const auto lower = f.doc.target().layer;
    expect(s.create_layer(f.doc.target()), Verdict::Ready, "add layer");
    const auto upper = f.doc.target();
    const auto draft = s.prepare(edit_scope(s));
    require(draft && s.present(draft) && s.activate(Control::Scope) == Command::Handled,
            "confirm draft");
    expect(s.select_layer(upper, lower), Verdict::Ready, "change confirmed layer");
    expect(s.status(), Verdict::Stale, "confirmed scope");
    require(s.activate(Control::Send) == Command::Ignored &&
            !s.dispatch(draft, ai::Consent::Granted) && s.cancel(draft), "sent stale draft");
    auto selected = read(f.doc);
    const auto job = submit(s);
    expect(s.select_layer(selected.target, upper.layer), Verdict::Ready, "leave requested layer");
    const auto other = read(f.doc);
    require(!s.receive(draft, upper, answer), "late draft displaced pending request");
    deliver(f, job);
    require(s.key(desktop::Key::Compare) == Command::Ignored && !s.preview(job.id) &&
            !f.ui.comparing(), "compared on unrelated layer");
    f.apply(s.accept(job.id), false, Verdict::Stale);
    f.verify(other, 0);
    expect(s.select_layer(other.target, lower), Verdict::Ready, "return to requested layer");
    selected.target.revision += 2;
    compare(f);
    f.apply(s.accept(job.id), false, Verdict::Stale);
    require(s.reject(job.id), "discard stale layer comparison");
    f.redraw(s.take_preview_damage());
    f.verify(selected, 0);
}

Snapshot adopt(Sheet& f) {
    auto& s = f.session;
    const auto original = read(f.doc);
    const auto job = submit(s);
    deliver(f, job);
    compare(f);
    const auto compared = f.screen;
    require(s.activate(Control::Accept) == Command::Accept, "explicit accept");
    f.apply(s.accept(job.id), true);
    auto adopted = read(f.doc);
    auto target = original.target;
    ++target.revision;
    require(adopted.layers.size() == original.layers.size() + 1 &&
            adopted.undo == original.undo + 1 && adopted.target == target &&
            std::equal(original.layers.begin(), original.layers.end(), adopted.layers.begin()) &&
            f.doc.undo_layer() == adopted.layers.back().id && adopted.gray == compared,
            "adoption changed original");
    const auto& added = adopted.layers.back();
    require(added.visible && added.opacity == 65535 && added.tiles == 1, "added layer properties");
    for (std::size_t i = 0; i < compared.size(); ++i) {
        const std::uint16_t alpha = original.gray[i] == compared[i] ? 0 : 42000;
        same("added layer alpha", added.alpha.at(i), alpha);
    }
    f.apply(s.accept(job.id), false, Verdict::Invalid);
    f.verify(adopted, 0);
    return adopted;
}

enum class Delivery { Comparing, Applying, WhileHidden, AfterRestore };

void visibility(bool opacity, Delivery when) {
    Sheet f;
    auto& s = f.session;
    const auto show = [&](Target t, bool on) {
        return opacity ? s.set_opacity(t, on ? 65535 : 0) : s.set_visible(t, on);
    };
    f.point(Event::Begin, {50, row, 21000, true});
    f.point(Event::End);
    f.apply(s.undo(), true);
    auto original = read(f.doc);
    const auto job = submit(s);
    const auto base = original.target;
    expect(show(base, true), Verdict::Ready, "unchanged property");
    for (int invalid : {-1, 65536})
        expect(s.set_opacity(base, invalid), Verdict::Invalid, "opacity range");
    f.verify(original, 1);
    if (when == Delivery::Comparing || when == Delivery::Applying) {
        deliver(f, job);
        compare(f);
        if (when == Delivery::Applying)
            require(s.activate(Control::Accept) == Command::Accept, "queue adoption");
    }
    expect(show(base, false), Verdict::Ready, "hide layer");
    auto hidden = original;
    ++hidden.target.revision;
    if (opacity) hidden.layers.back().opacity = 0;
    else hidden.layers.back().visible = false;
    std::fill(hidden.gray.begin(), hidden.gray.end(), 65535);
    if (when == Delivery::Comparing)
        require(!f.ui.comparing() && !s.take_preview_damage().empty(), "stale overlay retained");
    f.redraw(sheet); // Layer property changes require the host to redraw.
    f.verify(hidden, 0);
    if (when == Delivery::WhileHidden) deliver(f, job);
    expect(s.status(), Verdict::Stale, "hidden proposal");
    f.apply(s.accept(job.id), false, Verdict::Stale);
    expect(show(base, true), Verdict::Stale, "old layer setting");
    f.apply(s.mapped_ink({Event::Begin, pen_id, seed}, nib), false, Verdict::Invalid);
    f.apply(s.undo(), false, Verdict::Invalid);
    f.verify(hidden, 0);
    if (when == Delivery::WhileHidden)
        require(s.reject(job.id) && !s.prepare(edit_scope(s)), "new edit on hidden layer");
    expect(show(hidden.target, true), Verdict::Ready, "restore visibility");
    f.redraw(sheet);
    original.target.revision += 2;
    if (when == Delivery::AfterRestore) deliver(f, job);
    if (when != Delivery::WhileHidden) {
        compare(f);
        f.apply(s.accept(job.id), false, Verdict::Stale);
        require(s.reject(job.id), "discard after redisplay");
        f.redraw(s.take_preview_damage());
    }
    f.verify(original, 0);
    f.apply(s.undo(), true);
    require(f.doc.layers().canvas(base.layer).tile_count() == 0, "hidden undo lost previous ink");
    f.apply(s.redo(), true);
    original.target.revision += 2;
    f.verify(original, 0);
    if (when == Delivery::AfterRestore) {
        f.point(Event::Begin, {30, row, 23000, true});
        f.point(Event::End);
        auto manual = read(f.doc);
        adopt(f);
        f.apply(s.undo(), true);
        manual.target.revision += 2;
        f.verify(manual, 1);
        f.apply(s.undo(), true);
        original.target.revision += 4;
        f.verify(original, 2);
    }
}

void mixed_history() {
    Sheet f;
    auto& s = f.session;
    auto original = read(f.doc);
    auto adopted = adopt(f);
    const auto old = adopted.layers.back().id;
    expect(s.select_layer(adopted.target, old), Verdict::Ready, "select proposal layer");
    f.point(Event::Begin, {90, row, 20000, true});
    f.point(Event::Move, {100, row, 0, true});
    f.point(Event::Move, {110, row, 30000, true});
    f.point(Event::End);
    auto marked = read(f.doc);
    require(marked.target == Target{original.target.document, 4, old} && marked.undo == 3 &&
            f.doc.layers().canvas(old).alpha(110, row) == 30000, "missing ink on added layer");
    const auto bytes = f.doc.history_bytes();
    f.apply(s.undo(), true);
    adopted.target = {original.target.document, 5, old};
    f.verify(adopted, 1);
    f.apply(s.undo(), true);
    original.target.revision = 6;
    f.verify(original, 2);
    f.apply(s.undo(), true);
    LayerModel blank(width, height);
    f.verify(snapshot(blank, {original.target.document, 7, original.target.layer}, 0), 3);
    f.apply(s.redo(), true);
    original.target.revision = 8;
    f.verify(original, 2);
    f.apply(s.redo(), true);
    const auto fresh = f.doc.layers().layer_at(2).id;
    require(fresh != old && f.doc.undo_layer() == fresh, "reused proposal layer ID");
    expect(s.select_layer(f.doc.target(), old), Verdict::Invalid, "removed layer");
    adopted.layers.back().id = fresh;
    adopted.target = {original.target.document, 9, original.target.layer};
    f.verify(adopted, 1);
    f.apply(s.redo(), true);
    marked.layers.back().id = fresh;
    marked.target = {original.target.document, 10, original.target.layer};
    f.verify(marked, 0);
    require(f.doc.history_bytes() == bytes && f.doc.undo_layer() == fresh, "remapped history");
    f.apply(s.undo(), true);
    adopted.target.revision = 11;
    f.point(Event::Begin, seed);
    f.point(Event::Cancel);
    const auto unused = submit(s);
    deliver(f, unused);
    require(s.reject(unused.id), "reject during redo");
    f.verify(adopted, 1);
    f.point(Event::Begin, {65, row, 12345, true});
    f.point(Event::End);
    f.apply(s.redo(), false, Verdict::Invalid);
    require(f.doc.redo_depth() == 0 && f.doc.undo_layer() == original.target.layer,
            "new branch retained redo");
    f.apply(s.undo(), true);
    adopted.target.revision += 2;
    f.verify(adopted, 1);
}

// All stamps overlap. The response budget counts the full squares even
// when their union is smaller. Pressure one makes the centre count stamps.
ai::Edit stamps(int x, int y, std::initializer_list<int> radii, int expected_area) {
    ai::Edit result;
    int area = 0;
    for (int r : radii) {
        result.dabs.push_back({x, y, r, 1});
        area += (2 * r + 1) * (2 * r + 1);
    }
    same("fixture area", area, expected_area);
    return result;
}

void large_selection(bool offset) {
    const int right = offset ? 32768 : 1920, bottom = offset ? 32768 : 1080;
    const Bounds area{right - 1920, bottom - 1080, right, bottom};
    ai::Session s(35, right, bottom);
    const auto& doc = s.document();
    const auto& layers = doc.layers();
    require(s.activate(Control::Assistant) == Command::Handled, "large assistant");
    if (offset) {
        constexpr std::array small_edit{core::Dab{5, 5, 1, 1}};
        for (const auto bad : {Bounds{0, 0, 1921, 1080}, Bounds{0, 0, 1920, 1081},
                               Bounds{0, 0, 7459, 278}, Bounds{0, 0, right, bottom}})
            require(!s.prepare(edit_scope(s, bad)) &&
                    !doc.validate_proposal(doc.target(), bad, small_edit), "oversize selection accepted");
        // Exactly one pixel below the area limit, with a different aspect ratio.
        const auto smaller = s.prepare(edit_scope(s, {0, 0, 1441, 1439}));
        require(smaller && s.cancel(smaller), "sub-limit selection rejected");
    }
    const auto dot = [&](int x, int y, std::uint16_t pressure) {
        const InkEvent first{Event::Begin, pen_id, {x, y, pressure, true}};
        require(s.mapped_ink(first, {}).verdict == Verdict::Ready &&
                s.mapped_ink({Event::End, pen_id, {}}, {}).committed, "large mark");
    };
    dot(area.left + 7, area.top + 4, 65535);
    expect(s.create_layer(doc.target()), Verdict::Ready, "large upper layer");
    dot(area.left, area.top, 7000);
    dot(area.left + 12, area.top + 9, 10001);
    dot(right - 1, bottom - 1, 29000);
    expect(s.set_opacity(doc.target(), 32768), Verdict::Ready, "large opacity");
    const auto source = doc.target();
    const auto depth = doc.undo_depth();
    ai::RequestId cancelled{};
    if (!offset) {
        const auto centre = submit(s, {480, 270, 1440, 810});
        cancelled = centre.id;
        require(centre.alpha.size() == 960 * 540 &&
                std::all_of(centre.alpha.begin(), centre.alpha.end(), [](auto a) { return a == 0; }) &&
                !s.prepare(edit_scope(s, area)) &&
                s.cancel(cancelled), "replaced active scope");
    }
    auto job = submit(s, area);
    if (cancelled)
        require(cancelled != job.id && !s.receive(cancelled, source, ai::Edit{{{960, 540, 1, 1}}}),
                "cancelled selection reused on same target");
    same("selection size", job.alpha.size(), std::size_t{1920 * 1080});
    const auto check_selection = [&] {
        const auto& selected = layers.canvas(source.layer);
        same("last selected pixel", selected.alpha(right - 1, bottom - 1), std::uint16_t{29000});
        std::size_t index = 0;
        for (int y = area.top; y < bottom; ++y)
            for (int x = area.left; x < right; ++x)
                same("selection alpha", job.alpha[index++], selected.alpha(x, y));
    };
    check_selection();

    const int x = offset ? right - 1 : 960, y = offset ? bottom - 1 : 540;
    const auto refuse = [&](const ai::Edit& edit) {
        require(!s.receive(job.id, source, edit) && s.proposals().phase() == ai::Phase::Pending &&
                !s.workspace().unread() && !s.preview(job.id) && doc.target() == source &&
                doc.undo_depth() == depth && !doc.redo_depth() && layers.layer_count() == 3,
                "invalid large reply changed job or document");
    };
    ai::Edit valid;
    if (offset) {
        job.scope.region = Bounds{0, 0, right, bottom}; // Detached edits cannot enlarge consent.
        refuse({{{x, y, 1, 1}, {area.left, area.top + 10, 1, 1}}});
        valid.dabs.assign(257, {x, y, 1, 1});
        refuse(valid);
        valid.dabs.pop_back();
    } else {
        refuse(stamps(x, y, {228, 228, 228, 228, 228, 1, 3, 3, 32}, 1048577));
        valid = stamps(x, y, {250, 250, 250, 250, 1, 1, 57, 88}, 1048576);
    }
    require(s.receive(job.id, source, valid) && s.key(desktop::Key::Compare) == Command::Compare,
            "limit reply unavailable for comparison");
    const Bounds sample{x, y, x + 1, y + 1};
    std::array<std::uint16_t, 1> preview{};
    require(!s.render({sample, preview, 1}, sample, sample).empty() &&
            preview[0] < layers.sample_gray(x, y), "large preview invisible");
    require(s.activate(Control::Accept) == Command::Accept && s.accept(job.id).committed,
            "limit adoption failed");
    const auto check = [&](std::uint64_t version) {
        check_selection();
        const auto added = layers.layer_at(3).id;
        require(layers.layer_count() == 4 && doc.target() == Target{source.document, version, source.layer} &&
                doc.undo_depth() == depth + 1 && !doc.redo_depth() &&
                layers.canvas(added).alpha(x, y) == valid.dabs.size() &&
                layers.sample_gray(x, y) == preview[0],
                "large adoption differs from review");
        return added;
    };
    const auto old = check(source.revision + 1);
    require(s.undo().committed && layers.layer_count() == 3 && doc.undo_depth() == depth &&
            doc.redo_depth() == 1 && doc.target().revision == source.revision + 2,
            "large proposal undo");
    check_selection();
    require(s.redo().committed && check(source.revision + 3) != old, "large proposal redo");
}
} // namespace live
} // namespace

bool run_gap_checks(std::ostream& report) {
    using Status = input::InputStatus;
    constexpr Case cases[]{{"G ZERO", [] { gap_check(Middle::Zero); }},
                           {"G MISSING", [] { gap_check(Middle::Missing); }},
                           {"G MAPPED_ZERO", [] { live::mapped_gap(Status::ZeroPressure); }},
                           {"G MAPPED_MISSING", [] { live::mapped_gap(Status::MissingPressure); }},
                           {"G MAPPED_FOREIGN", [] { live::mapped_gap(Status::Ignored); }},
                           {"G OMITTED", [] { live::mapped_gap(std::nullopt); }}};
    return run_cases(report, cases);
}

bool run_input_mix_checks(std::ostream& report) {
    constexpr Case cases[]{
        {"X OTHER_MOVE", [] { live::input_mix(false, Action::Update, 512); }},
        {"X OTHER_ZERO", [] { live::input_mix(false, Action::Update, 0); }},
        {"X OTHER_UP", [] { live::input_mix(false, Action::Up, 0); }},
        {"X OTHER_CANCEL", [] { live::input_mix(false, Action::Cancel, 0); }},
        {"X SAME_MOVE", [] { live::input_mix(true, Action::Update, 512); }},
        {"X SAME_ZERO", [] { live::input_mix(true, Action::Update, 0); }},
        {"X SAME_UP", [] { live::input_mix(true, Action::Up, 0); }},
        {"X SAME_CANCEL", [] { live::input_mix(true, Action::Cancel, 0); }}};
    return run_cases(report, cases);
}

bool run_session_checks(std::ostream& report) {
    using live::Delivery;
    constexpr Case cases[]{{"S4 MAPPED_INK", [] { live::mapped_stroke(false); }},
                           {"S4 MAPPED_ERASER", [] { live::mapped_stroke(true); }},
                           {"S4 WAITING 12", live::arrivals},
                           {"S4 INTERRUPTED_REVIEW", live::interrupted_review},
                           {"S4 STALE_SCOPE", live::stale_selection},
                           {"S4 HIDE_COMPARING", [] { live::visibility(false, Delivery::Comparing); }},
                           {"S4 HIDE_APPLYING", [] { live::visibility(false, Delivery::Applying); }},
                           {"S4 WHILE_HIDDEN", [] { live::visibility(false, Delivery::WhileHidden); }},
                           {"S4 AFTER_SHOW", [] { live::visibility(false, Delivery::AfterRestore); }},
                           {"S4 FADE_COMPARING", [] { live::visibility(true, Delivery::Comparing); }},
                           {"S4 FADE_APPLYING", [] { live::visibility(true, Delivery::Applying); }},
                           {"S4 WHILE_TRANSPARENT", [] { live::visibility(true, Delivery::WhileHidden); }},
                           {"S4 AFTER_FADE", [] { live::visibility(true, Delivery::AfterRestore); }},
                           {"S4 MIXED_HISTORY", live::mixed_history},
                           {"S4 FULL_HD", [] { live::large_selection(false); }},
                           {"S4 OFFSET_SELECTION", [] { live::large_selection(true); }}};
    return run_cases(report, cases);
}
} // namespace slopigment::studio::qa

namespace slopigment::studio::qa {
namespace {
namespace codecs {
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
using project::Error;
using project::Project;

template<class Exception = std::invalid_argument>
void must_reject(auto operation, const char* reason) {
    try { operation(); }
    catch (const Exception&) { return; }
    throw std::runtime_error(reason);
}

// Fixtures have two independently owned, same-named planes. Only the lower
// layer contributes to the preview. The selected ID is not the highest ID.
Project original(int w, int h) {
    Project p{static_cast<unsigned>(w), static_cast<unsigned>(h), 350, 3, 49,
              0x8000'0000'0000'0005ull, {}};
    color::Surface paint(w, h);
    paint.set_pixel(0, 0, color::from_srgb8({255, 0, 0, 255}));
    paint.set_pixel(w - 1, 0, color::from_srgb8({0, 255, 0, 128}));
    paint.set_pixel(0, h - 1, color::from_srgb8({0, 0, 255, 64}));
    paint.set_pixel(w - 1, h - 1, color::from_srgb8({255, 255, 0, 1}));
    Bytes rgba(4u * w * h);
    paint.export_srgb8(rgba);
    p.layers.push_back({42, true, 32768, "線", rgba});
    for (std::size_t i = 0; i < rgba.size(); ++i)
        rgba[i] = static_cast<std::uint8_t>(i * 37u + i / 4u);
    rgba[3] = 0; // The project must preserve the hidden RGB at zero alpha.
    p.layers.push_back({3, false, 19711, "線", std::move(rgba)});
    return p;
}

Bytes save(const Project& p) {
    std::size_t expected = 52;
    for (const auto& l : p.layers) expected += 13 + l.name.size() + l.rgba.size();
    Bytes data;
    require(project::encode(p, data, expected) == Error::None &&
            data.size() == expected, "SLPJ size or exact budget");
    return data;
}

Project reopen(const Bytes& data, const Project& expected) {
    Project result;
    require(project::decode(data, result, data.size()) == Error::None &&
            result == expected && save(result) == data, "SLPJ reload or second encoding");
    return result;
}

// A bounded reader for the specific two-layer fixture, independent of the
// writer's offsets. Never seek by an unchecked length or trust an output count.
struct Section {
    View bytes;
    View take(std::size_t n) {
        require(n <= bytes.size(), "short PSD section");
        const auto result = bytes.first(n);
        bytes = bytes.subspan(n);
        return result;
    }
    std::uint32_t number(std::size_t n) {
        std::uint32_t value = 0;
        for (auto b : take(n)) value = value * 256 + b;
        return value;
    }
    Section block() { return {take(number(4))}; }
};

int opacity8(const project::Layer& layer) { return (layer.opacity + 128) / 257; }

// Check the editable planes before exposing the borrowed composite to each oracle.
View psd_composite(const Project& p, View data, std::u16string_view top_name = u"線") {
    Section file{data};
    const auto count = p.width * p.height;
    require(file.number(4) == 0x38425053 && file.number(2) == 1 &&
            !file.number(4) && !file.number(2) && file.number(2) == 4 &&
            file.number(4) == p.height && file.number(4) == p.width &&
            file.number(2) == 8 && file.number(2) == 3 && !file.number(4) &&
            !file.number(4), "PSD header");
    auto masks = file.block();
    auto layers = masks.block();
    require(!masks.number(4) && masks.bytes.empty() && p.layers.size() == 2 &&
            layers.number(2) == 65534, "PSD transparency or outer length");
    for (const auto& l : p.layers) {
        require(!layers.number(4) && !layers.number(4) && layers.number(4) == p.height &&
                layers.number(4) == p.width && layers.number(2) == 4, "PSD layer bounds");
        for (auto channel : {65535u, 0u, 1u, 2u})
            require(layers.number(2) == channel && layers.number(4) == count + 2,
                    "PSD channel descriptor");
        require(layers.number(4) == 0x3842494d && layers.number(4) == 0x6e6f726d &&
                layers.number(1) == static_cast<unsigned>(opacity8(l)) && !layers.number(1) &&
                layers.number(1) == (l.visible ? 0u : 2u) && !layers.number(1),
                "PSD blend, opacity or visibility");
        auto extra = layers.block();
        require(!extra.number(4) && !extra.number(4), "unexpected PSD mask or ranges");
        auto legacy = extra.number(1);
        extra.take(legacy + (3 - legacy % 4));
        require(extra.number(4) == 0x3842494d && extra.number(4) == 0x6c756e69, "PSD luni");
        auto name = extra.block();
        const auto expected = &l == &p.layers.back() ? top_name : std::u16string_view{u"線"};
        require(name.number(4) == expected.size(), "PSD Unicode length");
        for (auto unit : expected) require(name.number(2) == unit, "PSD Unicode name");
        require(!name.number(2) && name.bytes.empty() && extra.bytes.empty(), "PSD name boundary");
    }
    for (const auto& l : p.layers) for (auto channel : {3u, 0u, 1u, 2u}) {
        require(!layers.number(2), "unexpected PSD compression");
        const auto plane = layers.take(count);
        for (std::size_t i = 0; i < count; ++i)
            require(plane[i] == l.rgba[4 * i + channel], "PSD editable channel");
    }
    require(layers.bytes.empty() && !file.number(2) && file.bytes.size() == 4 * count,
            "PSD composite length or compression");
    return file.bytes;
}

void inspect_psd(const Project& p, View data, std::u16string_view top_name = u"線") {
    const auto count = p.width * p.height;
    const auto merged = psd_composite(p, data, top_name);
    const auto& visible = p.layers.front();
    for (std::size_t i = 0; i < count; ++i) {
        const int alpha = (visible.rgba[4 * i + 3] * opacity8(visible) + 127) / 255;
        require(merged[3 * count + i] == alpha, "PSD merged alpha");
        for (int c = 0; c < 3; ++c) {
            const int rgb = visible.rgba[4 * i + c];
            const int matted = (rgb * alpha + 255 * (255 - alpha) + 127) / 255;
            require(merged[c * count + i] == matted, "PSD merged RGB");
        }
    }
}

// Keep typed pixels and UTF-8 storage alive through the whole borrowed call.
struct Export {
    std::array<std::vector<psd::Rgba8>, 2> pixels;
    std::array<std::u8string, 2> names;
    std::array<psd::Layer, 2> layers;
    psd::Document doc;

    explicit Export(const Project& p)
        : doc{static_cast<int>(p.width), static_cast<int>(p.height), layers} {
        require(p.layers.size() == layers.size(), "expected two layers");
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const auto& l = p.layers[i];
            const auto& b = l.rgba;
            require(b.size() == 4 * p.width * p.height, "bad source size");
            pixels[i].reserve(b.size() / 4);
            for (std::size_t at = 0; at < b.size(); at += 4)
                pixels[i].push_back({b[at], b[at+1], b[at+2], b[at+3]});
            names[i].assign(l.name.begin(), l.name.end());
            layers[i] = {names[i], 0, 0, doc.width, doc.height, pixels[i], l.visible, opacity8(l)};
        }
    }
    Export(const Export&) = delete;
    Export& operator=(const Export&) = delete;
};

void project_psd() {
    for (int w = 3; w <= 257; ++w) {
        const int h = w / 2 + 1;
        const auto p = original(w, h);
        const auto data = save(p);
        auto edit = reopen(data, p);
        require(edit.next_layer_id() == 50 && !edit.layers.back().rgba[3] &&
                edit.layers.back().rgba[2] != 0, "lost high water ID or transparent RGB");
        const auto before = psd::write_psd(Export(edit).doc);
        inspect_psd(p, before);
        edit.layers.back().rgba[3] = 255;
        const auto changed = save(edit);
        const auto after = psd::write_psd(Export(reopen(changed, edit)).doc, before.size());
        inspect_psd(edit, after);
        require(changed != data && after != before && after.size() == before.size() &&
                std::ranges::equal(View(before).last(4 * p.width * p.height),
                                   View(after).last(4 * p.width * p.height)),
                "hidden layer edit leaked or disappeared");
        if (w == 65) {
            // A comparison of the merged image alone would miss this edit.
            must_reject<std::runtime_error>([&] { inspect_psd(p, after); }, "missed hidden change");
            must_reject<std::runtime_error>([&] { inspect_psd(p, View(before).first(before.size() - 1)); },
                                            "missed short preview");
        }
        require(psd::write_psd(Export(reopen(data, p)).doc) == before,
                "original cannot be reopened independently");
        // Reopen the visible colour plane, preserving the hidden straight
        // RGB by keeping that other layer out of the premultiplied surface.
        auto corrected = reopen(changed, edit);
        corrected.selected_id = corrected.layers.front().id;
        color::Surface surface(w, h);
        auto& plane = corrected.layers.front().rgba;
        surface.import_srgb8(plane);
        surface.blend_pixel(1, 1, color::from_srgb8({255, 0, 255, 128}));
        surface.export_srgb8(plane);
        auto expected = edit;
        expected.selected_id = 42;
        constexpr std::array<std::uint8_t, 4> dot{255, 0, 255, 128};
        std::ranges::copy(dot, expected.layers.front().rgba.begin() + 4 * (w + 1));
        const auto fixed = reopen(save(corrected), expected);
        inspect_psd(expected, psd::write_psd(Export(fixed).doc));
    }
}

// Bitwise CRC, also used on an otherwise valid control, so corrupt fields
// cannot be rejected solely by the integrity check.
void replace_crc(Bytes& data) {
    std::uint32_t crc = 0xffffffffu;
    for (auto b : View(data).first(data.size() - 4)) {
        crc ^= b;
        for (int i = 0; i < 8; ++i)
            crc = crc & 1 ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    for (int i = 0; i < 4; ++i)
        data[data.size() - 4 + i] = static_cast<std::uint8_t>(~crc >> (8 * i));
}

void malformed() {
    const auto p = original(7, 3);
    const auto good = save(p);
    const auto previous = original(5, 2);
    auto destination = previous;
    const auto invalid = [&](View bytes, Error error) {
        same("SLPJ error", project::decode(bytes, destination), error);
        require(destination == previous, "failed decode replaced existing work");
    };
    for (std::size_t end = 0; end < good.size(); ++end)
        invalid(View(good).first(end), Error::Truncated);
    auto damaged = good;
    replace_crc(damaged);
    require(damaged == good, "independent CRC disagrees");
    auto edited = p;
    edited.layers.back().rgba.back() ^= 1;
    damaged[damaged.size() - 5] ^= 1;
    invalid(damaged, Error::ChecksumMismatch);
    replace_crc(damaged);
    require(reopen(damaged, edited) == edited, "valid checksum repair did not load");
    damaged = good;
    for (std::size_t i = 0; i < good.size(); ++i) {
        for (unsigned bit = 1; bit <= 128; bit *= 2) {
            damaged[i] ^= bit;
            require(project::decode(damaged, destination) != Error::None &&
                    destination == previous, "single bit damage accepted or leaked");
            damaged[i] ^= bit;
        }
    }
    damaged.push_back(0);
    invalid(damaged, Error::TrailingData);
    const auto field = [&](std::size_t at, std::initializer_list<std::uint8_t> value, Error e) {
        auto bytes = good;
        for (auto b : value) bytes.at(at++) = b;
        replace_crc(bytes);
        invalid(bytes, e);
    };
    constexpr std::size_t last = 48 + 13 + 3 + 7 * 3 * 4;
    field(4, {2}, Error::UnsupportedVersion);
    field(6, {2}, Error::InvalidCanvas);
    field(7, {0}, Error::InvalidCanvas);
    field(8, {255, 255, 255, 255}, Error::InvalidCanvas);
    field(8, {0, 128, 0, 0, 0, 128, 0, 0}, Error::LimitExceeded);
    field(20, {1, 1}, Error::LimitExceeded);
    field(24, {1}, Error::InvalidLayer);
    field(32, {3}, Error::InvalidLayer);
    field(40, {0,0,0,0,0,0,0,0}, Error::InvalidProjectId);
    field(last, {42}, Error::InvalidLayer);
    field(last + 8, {2}, Error::InvalidLayer);
    field(last + 11, {255, 255}, Error::LimitExceeded);
    field(last + 13, {0xed, 0xa0, 0x80}, Error::InvalidName);
    field(last + 13, {0xf0, 0x90, 0x80}, Error::InvalidName);
    auto partial = p;
    partial.layers.back().rgba.pop_back();
    auto preserved = save(previous);
    require(project::encode(partial, preserved) == Error::InvalidLayer &&
            preserved == save(previous), "short final layer replaced a valid save");
    require(project::decode(good, destination) == Error::None && destination == p,
            "failed to resume after malformed input");
}

void unsupported_psd() {
    const auto p = original(65, 3);
    Export out(p);
    const auto original_layer = out.layers.back();
    auto saved = psd::write_psd(out.doc);
    const auto previous = saved;
    const auto reject = [&](auto change) {
        auto& layer = out.layers.back();
        layer = original_layer;
        change(layer);
        must_reject([&] { saved = psd::write_psd(out.doc); }, "invalid hidden layer accepted");
        require(saved == previous, "PSD overwritten on failure");
    };
    for (auto mode : {psd::BlendMode::Screen, psd::BlendMode::Multiply,
                      static_cast<psd::BlendMode>(99)})
        reject([&](auto& l) { l.blend = mode; });
    reject([](auto& l) { l.has_mask = true; });
    reject([](auto& l) { l.clipped = true; });
    reject([](auto& l) { l.opacity = 256; });
    reject([](auto& l) { l.x = std::numeric_limits<std::int32_t>::max(); });
    reject([](auto& l) { l.pixels = l.pixels.subspan(1); });
    reject([](auto& l) { --l.width; }); // Trailing pixels cannot be dropped.
    reject([](auto& l) { l.name = l.name.substr(0, 2); });
    out.layers.back() = original_layer;
    require(psd::write_psd(out.doc) == previous, "PSD retry changed");
}

// The two formats count name length in different units. A valid project
// must stay editable even if its hidden layer prevents delivery.
void name_units() {
    auto p = original(5, 3);
    auto previous = psd::write_psd(Export(p).doc);
    for (int ascii : {252, 253, 254, 1020}) {
        p.layers.back().name = std::string(ascii, 'a') + "\xf0\x90\x80\x80"; // U+10000
        const auto encoded = save(p);
        const auto loaded = reopen(encoded, p);
        const Export out(loaded);
        if (ascii + 2 <= 255) {
            previous = psd::write_psd(out.doc);
            const auto name = std::u16string(ascii, u'a') + u"\U00010000";
            (void)psd_composite(p, previous, name);
        } else {
            const auto kept = previous;
            must_reject([&] { previous = psd::write_psd(out.doc); }, "long PSD name truncated");
            require(previous == kept && save(loaded) == encoded, "name rejection changed source or output");
        }
    }
    auto saved = save(p);
    const auto old = saved;
    p.layers.back().name += 'x';
    require(project::encode(p, saved) == Error::LimitExceeded && saved == old, "long SLPJ name");
    p.layers.back().name = "線";
    const auto retried = reopen(save(p), p);
    inspect_psd(p, psd::write_psd(Export(retried).doc));
}

void limits() {
    const auto p = original(129, 65);
    const auto good = save(p);
    const auto old = original(7, 3);
    auto dest = old;
    auto bytes = save(old);
    const Export out(p);
    const auto psd_data = psd::write_psd(out.doc);
    for (std::size_t delta : {1u, 4u, 32u}) {
        require(project::encode(p, bytes, good.size() - delta) == Error::LimitExceeded &&
                bytes == save(old), "short encode budget");
        require(project::decode(good, dest, good.size() - delta) == Error::LimitExceeded &&
                dest == old, "short decode budget");
        must_reject<std::length_error>([&] { bytes = psd::write_psd(out.doc, psd_data.size() - delta); },
                                       "short PSD budget");
        require(bytes == save(old), "budget failure replaced old data");
    }
    must_reject<std::length_error>([&] {
        (void)psd::write_psd({30000, 30000, out.layers}, std::numeric_limits<std::size_t>::max());
    }, "PSD file limit bypassed");
    require(psd::write_psd(out.doc, psd_data.size()) == psd_data && save(p) == good,
            "exact budget retry");
    const auto& rgba = p.layers.front().rgba; // Four distant occupied tiles.
    color::Surface surface(129, 65, 3);
    surface.set_pixel(64, 64, {101, 102, 103, 104});
    Bytes scratch(rgba.size(), 17);
    const auto unchanged = scratch;
    const auto short_view = std::span{scratch}.first(scratch.size() - 1);
    must_reject([&] { surface.export_srgb8(short_view); }, "partial export buffer accepted");
    must_reject([&] { surface.import_srgb8(short_view); }, "partial import buffer accepted");
    must_reject<std::length_error>([&] { surface.import_srgb8(rgba); }, "tile limit ignored");
    require(scratch == unchanged && surface.tile_count() == 1 &&
            surface.pixel(64, 64) == color::Rgba16{101, 102, 103, 104},
            "failed import changed sparse surface");
    color::Surface full(129, 65, 4);
    full.import_srgb8(rgba);
    full.export_srgb8(scratch);
    require(full.tile_count() == 4 && scratch == rgba, "exact tile budget");
}

void transparent_mix() {
    using namespace color;
    const auto ink = from_srgb8({255, 0, 0, 255});
    const auto clear = from_srgb8({0, 0, 255, 0});
    const auto blue = from_srgb8({0, 0, 255, 255});
    Surface gradient(17, 1);
    for (int part = 0; part <= 16; ++part) {
        const auto mixed = mix_swatches(ink, clear, part, 16);
        const auto red = (65535 * (16 - part) + 8) / 16;
        require(mixed == mix_swatches(ink, from_srgb8({255, 0, 0, 0}), part, 16) &&
                mixed.r == red && mixed.a == red && !mixed.g && !mixed.b, "transparent fringe");
        gradient.set_pixel(part, 0, {0, 0, 0, 65535});
        gradient.blend_pixel(part, 0, mixed);
        require(gradient.pixel(part, 0).r == red && !gradient.pixel(part, 0).b,
                "hidden pigment reached black");
    }
    require(mix_swatches(ink, blue, 1, 2).b == 32768, "visible blue control");
    must_reject([&] { (void)mix_swatches(ink, clear, 1, 0); }, "invalid ratio");
    auto p = original(17, 1);
    gradient.export_srgb8(p.layers.front().rgba);
    auto stored = reopen(save(p), p);
    const auto& rgba = stored.layers.front().rgba;
    require(rgba[32] == 188 && !rgba[33] && !rgba[34] && rgba[35] == 255,
            "midpoint after sRGB export");
}

// Two visible layers. Black underneath makes each output channel a single
// rational product, independently of the PSD writer's compositing algorithm.
void visible_gradient() {
    constexpr int w = 257, count = 3 * w;
    auto p = original(w, 3);
    auto& base = p.layers.front();
    auto& top = p.layers.back();
    base.opacity = 65535;
    top.visible = true;
    for (int i = 0; i < count; ++i) {
        std::fill_n(base.rgba.begin() + 4 * i, 3, 0);
        base.rgba[4 * i + 3] = 255;
    }
    const auto red = color::from_srgb8({255, 0, 0, 255});
    const auto clear = color::from_srgb8({0, 0, 255, 0});
    const auto step = [](int x) { return (255 * x + 128) / 256; };
    for (int x = 0; x < w; ++x) {
        const auto mixed = color::to_srgb8(color::mix_swatches(red, clear, x, w - 1));
        const auto alpha = step(256 - x);
        require(mixed.a == alpha && !mixed.b && !mixed.g && mixed.r == (alpha ? 255 : 0),
                "premultiplied ramp changed before save");
        // Row 0 uses the real mixer. Rows 1 and 2 are straight-byte controls,
        // varying the invisible endpoint's colour only.
        const auto put = [&](int y, int r, int b) {
            const auto at = 4 * (w * y + x);
            top.rgba[at] = static_cast<std::uint8_t>(r);
            top.rgba[at+1] = 0;
            top.rgba[at+2] = static_cast<std::uint8_t>(b);
            top.rgba[at+3] = static_cast<std::uint8_t>(alpha);
        };
        put(0, mixed.r, mixed.b);
        put(1, alpha, step(x));
        put(2, 255, 0);
    }
    for (int opacity = 0; opacity <= 255; ++opacity) {
        top.opacity = static_cast<std::uint16_t>(opacity * 257);
        const auto loaded = reopen(save(p), p);
        const auto bytes = psd::write_psd(Export(loaded).doc);
        const auto merged = psd_composite(p, bytes);
        for (int i = 0; i < count; ++i) {
            const int coverage = top.rgba[4*i+3] * opacity;
            require(merged[3*count+i] == 255, "black ground no longer opaque");
            for (int c = 0; c < 3; ++c)
                require(merged[c*count+i] == (top.rgba[4*i+c] * coverage + 32512) / 65025,
                        "visible PSD stack disagrees with coverage");
        }
        if (opacity == 255) {
            const auto blue = merged.subspan(2 * count, count);
            require(!blue[128] && blue[w+128] == 64 && !blue[2*w+128] &&
                    merged[128] == 128, "transparent hue controls lost sensitivity");
        }
    }
}

void lift() {
    for (bool split : {false, true}) {
        integration::Session s(89, width, height);
        const auto& doc = s.document();
        const auto event = [&](Event kind, int x) {
            const bool end = kind == Event::End;
            const Sample tip{x, row, 32768, !end};
            const auto r = s.mapped_ink({kind, pen_id, tip}, {2, 1});
            require(r.verdict == Verdict::Ready && r.committed == end, "retrace contact");
        };
        event(Event::Begin, 8);
        event(Event::Move, 118);
        if (split) { event(Event::End, 118); event(Event::Begin, 118); }
        event(Event::Move, 8);
        event(Event::End, 8);
        const auto result = read(doc);
        const auto mid = row * width + 63;
        require(result.undo == (split ? 2u : 1u) && result.target.revision == result.undo &&
                result.layers.back().alpha[mid] == (split ? 49152 : 32768), "opacity on retrace");
        require(s.undo().committed && read(doc).layers.back().alpha[mid] == (split ? 32768 : 0) &&
                s.redo().committed && read(doc).layers == result.layers, "retrace history");
    }
}

void recorded_batches() {
    constexpr Brush nib{2, 1};
    constexpr Sample path[]{{2,row,1,true}, {9,row,7,true}, {22,row,18000,true},
        {27,row,0,true}, {52,row,30000,true}, {64,row,65535,true}, {64,row,512,true},
        {84,row,13579,true}, {-1,row,500,true}, {106,row,1200,true}, {130,row,65535,true}};
    integration::Session s(123, width, height);
    const auto& doc = s.document();
    const auto target = doc.target();
    std::vector<Sample> input(std::begin(path), std::end(path));
    recording::CommandQueue q;
    require(q.start(0, {target.document, 2, 1, input.size()}) &&
            q.push(10, {target, Origin::Human, recording::Action::Stroke, nib, input, 1})
                == recording::Push::Stored, "record stroke");
    std::fill(input.begin(), input.end(), Sample{});
    require(q.stop(11) && !q.front(9) && q.front(10), "recorded timing");
    const auto& cmd = q.front()->item;
    require(cmd.target == target && cmd.samples.size() == std::size(path) &&
            cmd.brush.radius == nib.radius && cmd.brush.spacing == nib.spacing && !cmd.brush.eraser,
            "recorded settings");
    for (std::size_t i = 0; i < std::size(path); ++i) {
        const auto a = cmd.samples[i], b = path[i];
        require(a.x == b.x && a.y == b.y && a.pressure == b.pressure && a.contact == b.contact,
                "sample changed after recording");
        const auto event = i ? Event::Move : Event::Begin;
        expect(s.mapped_ink({event, pen_id, b}, nib).verdict, Verdict::Ready, "single sample");
        if (i == 0) require(doc.layers().canvas(target.layer).alpha(2, row) == 1,
                            "minimum pressure lost before movement");
    }
    require(s.mapped_ink({Event::End, pen_id, {}}, nib).committed, "single contact commit");
    const auto expected = read(doc).layers.back().alpha;
    // The next interpolated centre at x=3 still covers x=2 at pressure 2.
    require(expected[row * width + 2] == 2 && !expected[row * width + 37] &&
            expected[row * width + 64] == 65535 && !expected[row * width + 96],
            "lost faint endpoint or crossed break");
    brush::FixedPen fixed(width, height, nib);
    fixed.append(path);
    const auto uniform = pixels(fixed.finish(), width, height);
    brush::Replay dynamic(width, height, {}, {4, 6});
    dynamic.append(path);
    const auto tapered = pixels(dynamic.finish(), width, height);
    for (std::size_t n = 1; n <= std::size(path); ++n) {
        Canvas canvas(width, height);
        Stroke stroke(canvas, cmd.brush);
        brush::FixedPen constant(width, height, cmd.brush);
        brush::Replay pen(width, height, {}, {4, 6});
        auto rest = cmd.samples;
        while (!rest.empty()) {
            const auto batch = rest.first(std::min(n, rest.size()));
            stroke.append(batch);
            constant.append(batch);
            pen.append(batch);
            rest = rest.subspan(batch.size());
            require(stroke.append(rest.first(0)).empty() && constant.append(rest.first(0)).empty() &&
                    pen.append(rest.first(0)).empty(),
                    "empty batch damaged replay");
        }
        stroke.finish();
        check_pixels("recording to stroke", pixels(canvas, width, height), expected);
        check_pixels("fixed replay", pixels(constant.finish(), width, height), uniform);
        check_pixels("tapered replay", pixels(pen.finish(), width, height), tapered);
    }
    require(q.pop() && !q.front() && !q.status().payload_bytes, "unconsumed sample data");
}

// Feed all contiguous partitions to the streaming stroke and the same
// samples as individual events to Session. Observe each prefix before End.
void partition_history() {
    constexpr Sample path[]{{5,row,1,true}, {13,row,32768,true}, {40,row,32768,true},
        {64,row,32768,true}, {13,row,32768,true}, {13,row,0,true}, {87,row,32768,true},
        {111,row-3,128,true}, {126,row,65535,true}};
    constexpr auto n = std::size(path);
    const auto seed = [](integration::Session& s) {
        require(s.mapped_ink({Event::Begin, pen_id, {2,row,10000,true}}, {3,1}).verdict == Verdict::Ready &&
                s.mapped_ink({Event::End, pen_id, {129,row,10000,true}}, {3,1}).committed,
                "replay underpaint");
    };
    const auto feed = [](integration::Session& s, Brush brush, Sample point, std::size_t index) {
        const auto result = s.mapped_ink({index ? Event::Move : Event::Begin, pen_id, point}, brush);
        require(result.verdict == Verdict::Ready && !result.committed && s.document().drawing(),
                "batch prematurely committed");
    };
    for (bool erase : {false, true}) {
        const Brush brush{2, 1, erase};
        integration::Session ref(931, width, height);
        seed(ref);
        const auto before = read(ref.document());
        std::array<Snapshot, n> prefixes;
        for (std::size_t i = 0; i < n; ++i) {
            feed(ref, brush, path[i], i);
            prefixes[i] = read(ref.document());
        }
        require(ref.mapped_ink({Event::End, pen_id, {}}, brush).committed, "reference lift");
        const auto after = read(ref.document());
        const auto& alpha = after.layers.back().alpha;
        require(after.undo == before.undo + 1 && after.target.revision == before.target.revision + 1 &&
                alpha[row*width+28] == (erase ? 5000 : 37768) && alpha[row*width+76] == 10000 &&
                after.layers == prefixes.back().layers, "retrace, pressure break or reference commit");

        recording::CommandQueue queue;
        require(queue.start(0, {931, 1, 1, n}) &&
                queue.push(1, {before.target, Origin::Human, recording::Action::Stroke, brush, path, 2})
                    == recording::Push::Stored && queue.stop(2) && queue.front(), "record retrace");
        const auto& cmd = queue.front()->item;
        require(!first_sample_difference(path, cmd.samples) && cmd.brush.eraser == erase &&
                cmd.brush.radius == brush.radius && cmd.brush.spacing == brush.spacing &&
                cmd.origin == Origin::Human && cmd.action == recording::Action::Stroke &&
                cmd.target == before.target && cmd.stroke_id == 2, "recorded retrace metadata");
        for (unsigned cuts = 0; cuts < (1u << (n-1)); ++cuts) {
            integration::Session s(931, width, height);
            seed(s);
            const auto& doc = s.document();
            require(doc.target() == cmd.target, "replay target mismatch");
            Canvas surface = doc.layers().canvas(cmd.target.layer);
            Stroke replay(surface, cmd.brush);
            std::size_t start = 0;
            for (std::size_t end = 1; end <= n; ++end) {
                if (end < n && !(cuts & (1u << (end-1)))) continue;
                const auto batch = cmd.samples.subspan(start, end-start);
                replay.append(batch);
                require(replay.append(batch.first(0)).empty(), "empty replay batch");
                for (const auto sample : batch) feed(s, cmd.brush, sample, start++);
                expect(read(doc), prefixes[end-1]);
                check_pixels("partition prefix", pixels(surface, width, height),
                             prefixes[end-1].layers.back().alpha);
            }
            replay.finish();
            check_pixels("finished partition", pixels(surface, width, height), alpha);
            require(s.mapped_ink({Event::End, pen_id, {}}, cmd.brush).committed, "partition lift");
            expect(read(doc), after);
            require(s.undo().committed && doc.redo_depth() == 1 && read(doc).layers == before.layers &&
                    s.redo().committed && !doc.redo_depth() && doc.undo_depth() == after.undo &&
                    doc.target().revision == after.target.revision + 2 && read(doc).layers == after.layers,
                    "partition changed undo/redo");
        }
        require(queue.pop() && !queue.status().payload_bytes, "partition replay retained payload");
    }
}

void sample_integrity() {
    static constexpr Sample line[]{{8,row,32768,true}, {48,row,32768,true}, {88,row,32768,true}};
    // Without an external reference each nonempty subsequence is also a
    // legitimate short stroke. Neither a matching raster nor Stored proves completeness.
    const auto render = [&](std::span<const Sample> input, std::optional<std::size_t> mismatch) {
        recording::CommandQueue q;
        const recording::Command cmd{{932, 0, 1}, Origin::Human, recording::Action::Stroke, {2,1}, input};
        require(q.start(0, {932, 1, 1, 3}) && q.push(1, cmd) == recording::Push::Stored &&
                q.stop(2) && q.front(), "record short stroke");
        const auto points = q.front()->item.samples;
        require(!first_sample_difference(input, points) && first_sample_difference(line, points) == mismatch,
                "missing point not located");
        Canvas sheet(width, height);
        Stroke stroke(sheet, cmd.brush);
        for (const auto& point : points) stroke.append(std::span{&point, 1});
        stroke.finish();
        return pixels(sheet, width, height);
    };
    const auto all = render(line, std::nullopt);
    const Sample direct[]{line[0], line[2]};
    require(render(direct, 1) == all && render(std::span{line}.first(2), 2) != all,
            "straight or truncated control");
    const auto changed = [&](auto alter) {
        auto copy = std::to_array(line);
        alter(copy[1]);
        require(first_sample_difference(line, copy) == 1, "sample field silently lost");
    };
    changed([](Sample& p) { ++p.x; });
    changed([](Sample& p) { ++p.y; });
    changed([](Sample& p) { --p.pressure; });
    changed([](Sample& p) { p.contact = false; });
    const Sample reversed[]{line[0], line[2], line[1]};
    require(first_sample_difference(line, reversed) == 1 &&
            first_sample_difference(std::span{line}.first(2), line) == 2 &&
            first_sample_difference(line, {}) == 0 && !first_sample_difference({}, {}),
            "ordering or length mismatch");
}

void record_rejection() {
    using namespace recording;
    CommandQueue queue;
    static constexpr Sample points[]{{1, 2, 3, true}, {4, 5, 6, true}};
    const Command good{{72, 3, 6}, Origin::Automation, recording::Action::Stroke, {}, points};
    const auto reject = [&](Command bad, Failure why) {
        require(queue.start(0, {72, 2, 2, 2}) && queue.push(0, good) == Push::Stored &&
                queue.push(1, bad) == Push::Failed && queue.status().failure == why &&
                queue.status().pending == 1 && queue.front() &&
                !first_sample_difference(points, queue.front()->item.samples) && queue.pop() &&
                !queue.front(), "partial or unsupported command changed earlier entry");
    };
    auto bad = good;
    bad.samples = {};
    reject(bad, Failure::InvalidItem);
    bad = good;
    bad.origin = static_cast<Origin>(99);
    reject(bad, Failure::InvalidItem);
    bad = good;
    bad.brush.radius = 0;
    reject(bad, Failure::InvalidItem);
    bad = good;
    bad.brush.spacing = bad.brush.radius + 1;
    reject(bad, Failure::InvalidItem);
    bad = good;
    bad.action = recording::Action::Cancel;
    reject(bad, Failure::InvalidItem);
    bad.action = recording::Action::Undo;
    reject(bad, Failure::InvalidItem);
    bad.action = static_cast<recording::Action>(99);
    reject(bad, Failure::InvalidItem);
    bad = good;
    bad.target.document++;
    reject(bad, Failure::WrongSource);
    require(!queue.start(2, {72, 2, 2, CommandQueue::max_bytes}) &&
            queue.status().failure == Failure::InvalidSettings && !queue.status().reserved_bytes,
            "oversize command reservation");
}

void width_profiles() {
    // Same short path, two synthetic devices. Three measured points per
    // device, then a fourth pressure between anchors as a counterexample.
    const input::TrialDevice a{1, 1}, b{2, 1};
    input::TrialSession trial(a);
    const auto measure = [&](input::TrialDevice device, std::array<unsigned,3> values) {
        trial.change_device(device);
        for (auto raw : values) {
            trial.process(device, packet(Action::Down, 8, raw));
            for (int x = 9; x <= 14; ++x) trial.process(device, packet(Action::Update, x, raw));
            trial.process(device, packet(Action::Up, 14, 0));
        }
        require(trial.candidate() && trial.accept() && trial.current().points == values,
                "trial profile not accepted");
    };
    measure(a, {205, 512, 922});
    measure(b, {100, 256, 900});
    const auto thin = trial.current();
    trial.change_device(a);
    const auto standard = trial.current();
    const auto width_at = [](PressureCurve curve, std::optional<unsigned> raw,
                             bool axis = true, brush::Taper taper = {}, int x_probe = 18) {
        input::InputFilter filter(curve);
        brush::Replay line(40, height, {}, taper);
        for (int x = 8; x <= 28; ++x) {
            auto p = packet(x == 8 ? Action::Down : Action::Update, x, raw);
            p.pressure_expected = axis;
            if (const auto ink = filter.process(p)) line.append(ink->sample);
        }
        (void)filter.process(packet(Action::Up, 28, 0));
        const auto& raster = line.finish();
        int span = 0;
        for (int y = 0; y < height; ++y) span += raster.alpha(x_probe, y) != 0;
        return span;
    };
    require(width_at(standard, 512) == 11 && width_at(thin, 256) == 11 &&
            width_at(standard, 256) != 11 && width_at(thin, 512) != 11, "mid-pressure profile");
    require(width_at(standard, 1) == 3 && width_at(standard, 0) == 0 &&
            width_at(standard, {}) == 0 && width_at(standard, {}, false) == 19 &&
            width_at(standard, {}, false, {20, 20}) == 11, "short line width or fallback");
    for (int x : {8, 28})
        require(width_at(standard, 512, true, {}, x) == 11 &&
                width_at(standard, {}, false, {20, 20}, x) == 3, "taper endpoints lost");
}

void layouts() {
    docking::Workspace src, dst({800, 600, 144});
    require(src.set_left_handed(true) && src.set_width(docking::Panel::Layers, 321),
            "dock fixture");
    auto record = src.save();
    auto initial = dst.save();
    auto view = dst.layout();
    const auto reject = [&](View data) {
        require(!dst.restore(data) && dst.save() == initial && dst.layout() == view,
                "foreign or partial layout applied");
    };
    for (std::size_t i = 0; i < record.size(); ++i) reject(View(record).first(i));
    const auto data = save(original(7, 3));
    reject(View(data).first(record.size()));
    Project other;
    require(project::decode(record, other) == Error::BadMagic, "layout confused with project");
    for (auto& b : record) {
        b ^= 128;
        reject(record);
        b ^= 128;
    }
    require(dst.restore(record) && dst.save() == record && dst.layout().viewport == view.viewport,
            "restore lost DPI or layout");
}

void sprite_cells() {
    using sprite::Rgba;
    constexpr Rgba palette[]{{11, 22, 33, 255}, {60, 80, 200, 125}, {255, 0, 0, 255}};
    sprite::Document d(80, 48, palette, 2, 75);
    const auto first = d.frames().front().id, base = d.layers().front().id;
    const auto top = d.add_layer();
    d.pen({first, base}, 0, 0, 0);
    d.pen({first, top}, 79, 47, 1);
    const auto second = d.duplicate_frame(first);
    d.set_duration(second, 125);
    require(d.frame_at_time(74) == first && d.frame_at_time(75) == second &&
            d.frame_at_time(199) == second && d.frame_at_time(200) == first &&
            d.total_duration_ms() == 200, "sprite exposure boundary");
    d.erase({second, top}, 79, 47);
    require(d.undo() && d.composite(second, 79, 47) == palette[1] && d.redo(), "sprite history");
    const auto revision = d.revision();
    must_reject([&] { d.pen({second, top}, 0, 0, 3); }, "invalid palette index");
    require(d.revision() == revision && d.transparent_index() == 2 &&
            std::ranges::equal(d.palette(), palette), "sprite palette changed");
    for (auto f : {first, second}) for (int y = 0; y < 48; ++y) for (int x = 0; x < 80; ++x) {
        const bool ink = f == first && x == 79 && y == 47;
        const bool corner = !x && !y;
        require(d.pixel({f, top}, x, y) == (ink ? 1 : 2) &&
                d.pixel({f, base}, x, y) == (corner ? 0 : 2) &&
                d.composite(f, x, y) == (ink ? palette[1] : corner ? palette[0] : Rgba{}),
                "sprite cell edit escaped its frame or layer");
    }
}

// Select the ink again after hiding a second, locked layer. Its invisible
// dots straddle the first 16-to-8-bit rounding transition.
struct Manuscript {
    static constexpr int w = 257, h = 129;
    integration::Session session{901, w, h};
    const core::Document& doc = session.document();
    LayerId line = doc.target().layer, hidden{};

    void point(Event event, int x = 0, int y = 0, std::uint16_t pressure = 0) {
        const Sample sample{x, y, pressure, event == Event::Begin || event == Event::Move};
        const auto r = session.mapped_ink({event, pen_id, sample}, {1, 1});
        require(r.verdict == Verdict::Ready && r.committed == (event == Event::End),
                "snapshot edit");
    }
    void dot(int x, int y, std::uint16_t pressure) {
        point(Event::Begin, x, y, pressure);
        point(Event::End);
    }
    Manuscript() {
        dot(0, 0, 1);
        dot(0, h-1, 65535);
        dot(w-1, 0, 32768);
        dot(w-1, h-1, 50000);
        expect(session.set_opacity(doc.target(), 32768), Verdict::Ready, "line opacity");
        expect(session.create_layer(doc.target()), Verdict::Ready, "snapshot second layer");
        hidden = doc.target().layer;
        dot(63, 64, 128);
        dot(67, 64, 129);
        expect(session.set_opacity(doc.target(), 12345), Verdict::Ready, "hidden opacity");
        expect(session.set_visible(doc.target(), false), Verdict::Ready, "hide reference");
        expect(session.set_locked(doc.target(), true), Verdict::Ready, "lock reference");
        expect(session.select_layer(doc.target(), line), Verdict::Ready, "select ink");
    }
};

void snapshot_history() {
    Manuscript m;
    const auto& d = m.doc;
    const auto start = read(d);
    const auto& hidden = start.layers.back();
    require(start.layers.size() == 3 && hidden.id == m.hidden && !hidden.visible &&
            hidden.alpha[64 * m.w + 63] == 128 && hidden.alpha[64 * m.w + 67] == 129 &&
            start.gray[64 * m.w + 67] == 65535, "hidden source missing");
    for (int i = 0; i < 96; ++i) {
        const auto before = read(d);
        const auto reserved = d.history_bytes(), redo = d.redo_depth();
        const int x = 8 + 16 * (i % 16), y = 8 + 16 * (i / 16);
        m.point(Event::Begin, x - 1, y, 0);
        m.point(Event::Move, x, y, static_cast<std::uint16_t>(1000 + 31*i));
        require(d.drawing() && d.pending_bytes() && d.target() == before.target,
                "provisional state published");
        if (i % 4 == 0) {
            m.point(Event::Cancel);
            expect(read(d), before);
            require(d.history_bytes() == reserved && d.redo_depth() == redo, "cancel history");
        } else {
            m.point(Event::End);
            const auto next = read(d);
            require(next.layers[1].alpha[y * m.w + x] == 1000 + 31*i &&
                    next.layers.back() == hidden && next.target.revision == before.target.revision + 1,
                    "snapshot edit hit wrong layer");
            require(m.session.undo().committed && read(d).layers == before.layers &&
                    m.session.redo().committed && read(d).layers == next.layers, "snapshot history");
        }
        const auto cap = d.history_limits();
        require(!d.drawing() && !d.pending_bytes() && d.locked(m.hidden) &&
                d.undo_depth() + d.redo_depth() <= cap.max_edits && d.history_bytes() <= cap.max_bytes,
                "unbounded history or stale provisional ink");
    }
    require(d.undo_depth() == d.history_limits().max_edits && start.layers[1].alpha[8*m.w+24] == 0,
            "history eviction not exercised or old snapshot changed");
}

#ifdef SLOPIGMENT_QA_BRIDGE
// studio_bridge is built but absent from the baseline test_qa link line.
// Only the separately linked test exercises these production functions.
constexpr std::size_t stack_pixels = 2 * Manuscript::w * Manuscript::h;

// A QA-only raster copy. The caller knows the high-water ID for each fixture.
Project raster_copy(const bridge::Planes& planes, LayerId last) {
    Project p{static_cast<unsigned>(planes.width), static_cast<unsigned>(planes.height),
              300, planes.target.layer, last, 9001, {}};
    p.layers.reserve(planes.layers.size());
    for (const auto& plane : planes.layers) {
        project::Layer l{plane.id, plane.visible, plane.opacity, plane.name, {}};
        l.rgba.reserve(plane.pixels.size() * 4);
        for (const auto px : plane.pixels) l.rgba.insert(l.rgba.end(), {px.r, px.g, px.b, px.a});
        p.layers.push_back(std::move(l));
    }
    return p;
}

void export_copy(const Manuscript& m, const bridge::Snapshot& stored) {
    const auto planes = bridge::to_planes(stored, stack_pixels);
    const auto expanded = bridge::from_planes(planes, stack_pixels);
    require(planes.width == stored.width && planes.height == stored.height &&
            expanded.width == stored.width && expanded.height == stored.height &&
            planes.target == stored.target && expanded.target == stored.target &&
            planes.layers.size() == 2 && expanded.layers.size() == 2, "conversion changed target");
    require(planes.target.layer == m.line, "snapshot selected ink");
    for (std::size_t i = 0; i < planes.layers.size(); ++i) {
        const auto& plane = planes.layers[i];
        const auto& ref = stored.layers[i];
        const auto& back = expanded.layers[i];
        const auto matches = [&](const auto& l) {
            return l.id == ref.id && l.visible == ref.visible && l.name == ref.name &&
                   l.opacity == ref.opacity && l.locked == ref.locked && l.pixels.size() == ref.pixels.size();
        };
        require(matches(plane) && matches(back), "plane metadata");
        for (std::size_t j = 0; j < plane.pixels.size(); ++j) {
            const auto px = plane.pixels[j];
            const int err = int(back.pixels[j]) - ref.pixels[j];
            require(!px.r && !px.g && !px.b && back.pixels[j] == 257 * px.a &&
                    err >= -128 && err <= 128, "non-nearest alpha or hidden RGB");
        }
    }
    const auto p = raster_copy(planes, m.hidden);
    const auto data = save(p);
    const auto loaded = reopen(data, p);
    inspect_psd(loaded, psd::write_psd(Export(loaded).doc));
    const auto& hidden = loaded.layers.back().rgba;
    require(!hidden[4*(64*m.w+63)+3] && hidden[4*(64*m.w+67)+3] == 1, "hidden alpha transition");
}

void snapshot_codec() {
    Manuscript m;
    const auto& d = m.doc;
    const bridge::LayerNames names{d.target().document, {{m.line, "線"}, {m.hidden, "線"}}};
    const auto capture = [&] { return bridge::capture(d, names, stack_pixels); };
    const auto checked = [&] {
        const auto prior = read(d);
        auto stored = capture().value();
        require(stored.target == prior.target && stored.layers.size() == 2 &&
                stored.width == m.w && stored.height == m.h, "capture metadata");
        for (std::size_t i = 0; i < stored.layers.size(); ++i) {
            const auto& l = stored.layers[i];
            const auto& ref = prior.layers[i+1];
            require(l.id == ref.id && l.name == "線" && l.opacity == ref.opacity &&
                    l.visible == ref.visible && l.locked == d.locked(l.id) &&
                    l.pixels == ref.alpha, "capture differs from live layers");
        }
        return stored;
    };
    const auto stored = checked();
    m.point(Event::Begin, 12, 12, 0);
    require(!capture(), "snapshot while waiting for pressure");
    m.point(Event::Move, 20, 12, 51000);
    require(!capture(), "snapshot during edit");
    m.point(Event::Cancel);
    require(capture() == stored, "cancel changed captured state");
    m.dot(64, 64, 33333);
    const auto new_state = capture().value();
    require(new_state.layers != stored.layers && m.session.undo().committed &&
            capture().value().layers == stored.layers && m.session.redo().committed &&
            capture().value().layers == new_state.layers && stored.layers.front().pixels[64*m.w+64] == 0,
            "capture aliases live document or history");
    const auto after_redo = capture().value();
    require(after_redo.target.revision == new_state.target.revision + 2 &&
            check_proposal(after_redo.target, new_state.target, false) == Verdict::Stale,
            "history revived an old snapshot target");
    export_copy(m, stored);
    require(capture() == after_redo, "export modified the live document");
    // Keep the oldest copy alive beyond the Undo retention window.
    for (int i = 0; i < 72; ++i) {
        m.dot(8 + 16 * (i % 16), 8 + 16 * (i / 16),
              static_cast<std::uint16_t>(129 + 877 * i));
        const auto committed = checked();
        export_copy(m, committed);
        require(capture() == committed, "repeated export changed source");
    }
    require(stored.layers.front().pixels[8*m.w+8] == 0 &&
            checked().layers.front().pixels[8*m.w+8] == 129, "earliest copy reused");
}

void snapshot_limits() {
    Manuscript m;
    const auto& d = m.doc;
    m.dot(25, 41, 1234);
    require(m.session.undo().committed, "seed redo");
    const auto previous = read(d);
    const auto reserved = d.history_bytes();
    const auto snap = bridge::capture(d, stack_pixels).value();
    const auto planes = bridge::to_planes(snap, stack_pixels);
    for (auto limit : {std::size_t{0}, stack_pixels / 2, stack_pixels - 1}) {
        must_reject<std::length_error>([&] { (void)bridge::capture(d, limit); }, "capture cap");
        must_reject<std::length_error>([&] { (void)bridge::to_planes(snap, limit); }, "plane cap");
        must_reject<std::length_error>([&] { (void)bridge::from_planes(planes, limit); }, "ink cap");
    }
    must_reject([&] { (void)bridge::capture(d, bridge::LayerNames{902, {}}); }, "foreign names");
    auto bad = planes;
    bad.layers.back().pixels.back() = {0, 1, 0, 0};
    must_reject<std::domain_error>([&] { (void)bridge::from_planes(bad); }, "hidden RGB accepted");
    bad.layers.back().pixels.pop_back();
    must_reject([&] { (void)bridge::from_planes(bad); }, "partial plane accepted");
    auto partial = snap;
    partial.layers.back().pixels.pop_back();
    must_reject([&] { (void)bridge::to_planes(partial); }, "partial snapshot accepted");
    expect(read(d), previous);
    require(d.history_bytes() == reserved && d.redo_depth() == 1 && bridge::capture(d) == snap &&
            bridge::to_planes(snap) == planes && m.session.redo().committed, "failed conversion leaked");
    core::Document huge(911, 32768, 32768);
    must_reject<std::length_error>([&] { (void)bridge::capture(huge); }, "huge dense capture");
}
#endif

// Stress the last record, after a valid prefix of 255 individually drawn layers.
void late_layer() {
    constexpr int w = 5, h = 3;
    integration::Session session(930, w, h);
    const auto& doc = session.document();
    for (int i = 1; i <= 256; ++i) {
        if (i > 1) expect(session.create_layer(doc.target()), Verdict::Ready, "stack layer");
        const Sample dot{i % w, (i / w) % h, static_cast<std::uint16_t>(i * 255), true};
        require(session.mapped_ink({Event::Begin, pen_id, dot}, {}).verdict == Verdict::Ready &&
                session.mapped_ink({Event::End, pen_id, {}}, {}).committed, "stack mark");
        if (!(i % 2)) expect(session.set_visible(doc.target(), false), Verdict::Ready, "stack hide");
    }
    const auto state = read(doc);
    require(state.layers.size() == 257 && state.undo == doc.history_limits().max_edits &&
            !state.layers.back().visible && state.layers.back().id == state.target.layer,
            "incomplete stack or history retention");
    Project p{w, h, 300, state.target.layer, state.target.layer, 9001, {}};
    for (std::size_t i = 1; i < state.layers.size(); ++i) {
        const auto& l = state.layers[i];
        require(l.alpha.size() == w*h && l.alpha[(i / w % h) * w + i % w] == i * 255,
                "older layer lost after eviction");
        Bytes rgba(4*w*h);
        for (int n = 0; n < w*h; ++n) rgba[4*n+3] = static_cast<std::uint8_t>((l.alpha[n]+128) / 257);
        p.layers.push_back({l.id, l.visible, l.opacity, "線", std::move(rgba)});
    }
    p.layers.back().name = std::string(1021, 'x') + "線";
#ifdef SLOPIGMENT_QA_BRIDGE
    bridge::LayerNames names{state.target.document, {}};
    for (const auto& l : p.layers) names.by_id.emplace(l.id, l.name);
    constexpr auto total = 256 * w * h;
    const auto snap = bridge::capture(doc, names, total).value();
    const auto planes = bridge::to_planes(snap, total);
    require(snap.target == state.target && raster_copy(planes, p.last_layer_id) == p,
            "256-layer projection differs from session");
    must_reject<std::length_error>([&] { (void)bridge::capture(doc, names, total - 1); },
                                   "hidden layer evaded pixel budget");
#endif
    const auto data = save(p);
    constexpr auto last = 48 + 255 * (13 + 3 + w*h*4);
    require(data.size() == last + 13 + 1024 + 4*w*h + 4, "SLPJ record boundary");
    const auto old = original(5, 3);
    auto dest = old;
    const auto reject = [&](View bytes, Error error) {
        Error actual{};
#ifdef SLOPIGMENT_QA_ALLOCATIONS
        AllocationProbe meter{0, 0};
        meter.measure([&] { actual = project::decode(bytes, dest); });
        require(!meter.calls, "allocated before validating final layer");
#else
        actual = project::decode(bytes, dest);
#endif
        same("last layer error", actual, error);
        require(dest == old, "damaged final layer partially replaced destination");
    };
    for (std::size_t i = last; i < data.size(); ++i)
        reject(View(data).first(i), Error::Truncated);
    const auto damage = [&](auto edit, Error error) {
        auto bytes = data;
        edit(bytes);
        replace_crc(bytes);
        reject(bytes, error);
    };
    damage([](Bytes& b) { std::copy_n(b.begin()+48, 8, b.begin()+last); }, Error::InvalidLayer);
    damage([](Bytes& b) { b[last+8] = 0x80; }, Error::InvalidLayer);
    damage([](Bytes& b) { b[last+11] = 1; }, Error::LimitExceeded);
    damage([](Bytes& b) { b[last+13+1023] = 0; }, Error::InvalidName);
    damage([](Bytes& b) { b.erase(b.end()-5); }, Error::Truncated);
    damage([](Bytes& b) { b.insert(b.end()-4, 0); }, Error::TrailingData);
    damage([](Bytes& b) { b[20] = 1; }, Error::LimitExceeded);
    damage([](Bytes& b) { b[8] = b[12] = 0; b[9] = b[13] = 128; }, Error::LimitExceeded);
    require(project::decode(data, dest, data.size()-1) == Error::LimitExceeded && dest == old &&
            project::decode(data, dest, data.size()) == Error::None && dest == p &&
            save(dest) == data, "late failure retry");
    expect(read(doc), state);
}

// Run only under an external virtual-memory limit. Each dense allocation
// below needs more than 1 MiB. Cap the test's own reservations even if the
// caller forgets the process limit. Release them before producing diagnostics.
void memory_pressure() {
    constexpr int side = 769;
    const auto p = original(side, side);
    const auto encoded = save(p);
    const Export out(p);
    const auto old = original(3, 2);
    auto destination = old;
    auto bytes = save(old);
    const auto saved = bytes;
#ifdef SLOPIGMENT_QA_BRIDGE
    integration::Session session(900, side, side);
    const auto& d = session.document();
    const auto mark = [&](int x, std::uint16_t a) {
        require(session.mapped_ink({Event::Begin, pen_id, {x, 64, a, true}}, {}).verdict == Verdict::Ready &&
                session.mapped_ink({Event::End, pen_id, {}}, {}).committed, "memory probe mark");
    };
    mark(63, 128);
    mark(67, 129);
    require(session.set_visible(d.target(), false) == Verdict::Ready &&
            session.create_layer(d.target()) == Verdict::Ready, "memory probe layers");
    mark(512, 65535);
    require(session.undo().committed, "memory probe redo");
    const auto snap = bridge::capture(d).value();
    const auto planes = bridge::to_planes(snap);
    const auto history = d.history_bytes();
#endif
    constexpr std::size_t mib = 1024 * 1024;
    std::array<std::unique_ptr<std::byte[]>, 64> blocks;
    std::size_t used = 0;
    try {
        for (; used < blocks.size(); ++used) blocks[used] = std::make_unique<std::byte[]>(mib);
    } catch (const std::bad_alloc&) { /* The next block did not fit. */ }
    if (used == blocks.size()) {
        blocks = {};
        throw std::runtime_error("requires external 64 MiB address limit (ulimit -v 65536)");
    }
    const auto oom = [](auto convert) {
        try { convert(); }
        catch (const std::bad_alloc&) { return true; }
        return false;
    };
    const auto encode = project::encode(p, bytes, encoded.size());
    const auto decode = project::decode(encoded, destination, encoded.size());
    const auto writer = oom([&] { bytes = psd::write_psd(out.doc); });
#ifdef SLOPIGMENT_QA_BRIDGE
    const auto capture = oom([&] { (void)bridge::capture(d); });
    const auto forward = oom([&] { (void)bridge::to_planes(snap); });
    const auto reverse = oom([&] { (void)bridge::from_planes(planes); });
#endif
    blocks = {};
    require(encode == Error::OutOfMemory && decode == Error::OutOfMemory && writer &&
            destination == old && bytes == saved, "codec memory failure or old output");
    require(project::encode(p, bytes) == Error::None && bytes == encoded &&
            project::decode(bytes, destination) == Error::None && destination == p, "SLPJ retry");
    destination = Project{};
    bytes = Bytes{};
    inspect_psd(p, psd::write_psd(out.doc));
#ifdef SLOPIGMENT_QA_BRIDGE
    require(capture && forward && reverse && bridge::capture(d) == snap &&
            bridge::to_planes(snap) == planes && bridge::to_planes(bridge::from_planes(planes)) == planes &&
            d.history_bytes() == history && d.undo_depth() == 2 && d.redo_depth() == 1 &&
            session.redo().committed, "snapshot retry or history changed");
#endif
}


// Compare stamped host input with serial use of the public filter and core.
// Begin is positive so both receive a contact before the disputed update.
enum class PacketTest { Fresh, Zero, Touch, Repeat, Partial, Disconnect };

void packet_probe(PacketTest test) {
    constexpr Brush brush{2, 1};
    integration::Session s(311, width, height, {.brush = brush});
    input::InputFilter filter;
    core::Document ref(312, width, height);
    const auto send = [&](input::PointerInput p) {
        const auto event = filter.process(p);
        if (event) expect(ref.ink(ref.target(), *event, brush).verdict, Verdict::Ready, "filtered ink");
        p.x += s.workspace().layout().canvas().x;
        p.y += s.workspace().layout().canvas().y;
        if (const auto r = s.pointer(p)) expect(r->verdict, Verdict::Ready, "session packet");
        return event;
    };
    auto p = packet(Action::Down, 8, 512);
    p.stamp = {1, 1, 1};
    require(send(p).value().event == Event::Begin && s.document().drawing(), "numbered press");
    p.action = Action::Update;
    p.x = 12;
    p.stamp.sequence = 2;
    require(send(p).value().event == Event::Move, "first move");
    auto extra = p;
    extra.stamp.sequence = 3;
    switch (test) {
    case PacketTest::Fresh: break;
    case PacketTest::Zero: extra.pressure = 0; break;
    case PacketTest::Touch: extra.source = input::Source::Touch; break;
    case PacketTest::Repeat: extra.stamp.sequence = 2; break;
    case PacketTest::Partial: extra.stamp.sequence = 0; break;
    case PacketTest::Disconnect: extra.action = Action::Disconnect; extra.stamp = {1, 0, 0}; break;
    }
    const auto event = send(extra);
    if (test == PacketTest::Disconnect) {
        require(event.value().event == Event::Cancel && !s.document().drawing() &&
                !s.workspace().owner(), "disconnect left the pen active");
    } else {
        const bool accepted = test == PacketTest::Fresh || test == PacketTest::Zero;
        require(event.has_value() == accepted, "filter accepted malformed or duplicate stamp");
        p.x = 48;
        p.stamp.sequence = 4;
        (void)send(p);
        p.action = Action::Up;
        p.contact = false;
        p.stamp.sequence = 5;
        (void)send(p);
    }
    auto expected = read(ref);
    expected.target.document = 311;
    const auto actual = read(s.document());
    const auto mid = row * width + 28;
    const bool blank = test == PacketTest::Zero || test == PacketTest::Disconnect;
    require(expected.layers.back().alpha[mid] == (blank ? 0 : 32768), "packet reference");
    same("packet midpoint", actual.layers.back().alpha[mid], expected.layers.back().alpha[mid]);
    expect(actual, expected);
}


} // namespace codecs
} // namespace

bool run_packet_checks(std::ostream& report) {
    using namespace codecs;
    constexpr Case cases[]{
        {"fresh", [] { packet_probe(PacketTest::Fresh); }},
        {"zero", [] { packet_probe(PacketTest::Zero); }},
        {"touch", [] { packet_probe(PacketTest::Touch); }},
        {"repeat", [] { packet_probe(PacketTest::Repeat); }},
        {"partial_stamp", [] { packet_probe(PacketTest::Partial); }},
        {"disconnect", [] { packet_probe(PacketTest::Disconnect); }}};
    return run_cases(report, cases);
}

bool run_memory_checks(std::ostream& report) {
    constexpr Case cases[]{{"memory_pressure", codecs::memory_pressure}};
    return run_cases(report, cases);
}

#ifdef SLOPIGMENT_QA_ALLOCATIONS
AllocationProbe check_export_allocations() {
    using namespace codecs;
    Manuscript m;
    const auto& doc = m.doc;
    m.dot(19, 87, 54321);
    const auto redone = read(doc);
    require(m.session.undo().committed, "prepare redo for export failure");
    const auto prior = read(doc);
    const auto reserved = doc.history_bytes(), backups = doc.saved_tile_count();
    // Force non-inline name storage all the way through the last layer.
    const bridge::LayerNames names{prior.target.document,
                                  {{m.line, "線"}, {m.hidden, std::string(253, 'a') + "\xf0\x90\x80\x80"}}};
    const auto capture = [&] { return bridge::capture(doc, names, stack_pixels).value(); };
    const auto snap = capture();
    const auto planes = bridge::to_planes(snap);
    const auto expanded = bridge::from_planes(planes);
    const auto expected = raster_copy(planes, m.hidden);
    const auto encoded = save(expected);
    const auto preview = psd::write_psd(Export(expected).doc);
    inspect_psd(expected, preview, std::u16string(253, u'a') + u"\U00010000");
    const auto old = original(7, 3);
    const auto saved = save(old);
    const auto delivered = psd::write_psd(Export(old).doc);

    const auto attempt = [&](std::size_t fail, std::size_t limit, bool success) {
        AllocationProbe meter{fail, limit};
        bool finished = false;
        // Existing destinations are outside the incremental allocation budget.
        auto prior_bytes = saved;
        auto prior_project = old;
        auto prior_psd = delivered;
        try {
            meter.measure([&] {
                const auto raw = capture();
                const auto rgba = bridge::to_planes(raw, stack_pixels);
                const auto back = bridge::from_planes(rgba, stack_pixels);
                const auto copy = raster_copy(rgba, m.hidden);
                require(raw == snap && rgba == planes && back == expanded && copy == expected,
                        "partial snapshot or projection");
                auto bytes = std::move(prior_bytes);
                if (const auto e = project::encode(copy, bytes, encoded.size()); e != Error::None) {
                    require(e == Error::OutOfMemory && bytes == saved && copy == expected,
                            "failed encode changed previous save");
                    return;
                }
                auto loaded = std::move(prior_project);
                if (const auto e = project::decode(bytes, loaded, encoded.size()); e != Error::None) {
                    require(e == Error::OutOfMemory && loaded == old && bytes == encoded,
                            "failed decode changed destination");
                    return;
                }
                auto output = std::move(prior_psd);
                try {
                    output = psd::write_psd(Export(loaded).doc, preview.size());
                } catch (const std::bad_alloc&) {
                    require(output == delivered && loaded == expected && bytes == encoded,
                            "late export failure damaged prior outputs");
                    throw;
                }
                require(output == preview && bytes == encoded && loaded == expected, "export retry differs");
                finished = true;
            });
        } catch (const std::bad_alloc&) {
            require(meter.denied == 1, "unexpected system allocation failure");
        }
        require(finished == success && meter.denied == (success ? 0u : 1u) &&
                !meter.live && meter.peak <= limit, "allocation not exercised or storage retained");
        expect(read(doc), prior);
        require(capture() == snap && doc.redo_depth() == 1 && !doc.pending_bytes() &&
                doc.history_bytes() == reserved && doc.saved_tile_count() == backups,
                "failed export changed committed state");
        return meter;
    };
    // The two dense layers need 30 bytes per pixel across all representations
    // at once. Allow room for metadata but not another full alpha plane.
    constexpr std::size_t ceiling = 2 * 1024 * 1024;
    const auto normal = attempt(0, ceiling, true);
    require(normal.calls && normal.peak >= encoded.size() + preview.size(), "missing heap observations");
    for (std::size_t i = 1; i <= normal.calls; ++i) {
        require(attempt(i, ceiling, false).calls == i, "missed allocation ordinal");
        const auto retry = attempt(0, normal.peak, true);
        require(retry.peak == normal.peak && retry.calls == normal.calls, "allocation drift on retry");
    }
    (void)attempt(0, normal.peak - 1, false);
    (void)attempt(0, normal.peak, true);
    require(m.session.redo().committed && read(doc).layers == redone.layers, "lost redo after pressure");
    return normal;
}
#endif

std::span<const Case> codec_cases() noexcept {
    using namespace codecs;
    static constexpr Case cases[]{
        {"snapshot_history", snapshot_history},
#ifdef SLOPIGMENT_QA_BRIDGE
        {"snapshot_codec", snapshot_codec}, {"snapshot_limits", snapshot_limits},
#endif
        {"project_psd", project_psd}, {"malformed", malformed}, {"unsupported_psd", unsupported_psd},
        {"late_layer", late_layer}, {"name_units", name_units},
        {"limits", limits}, {"transparent_mix", transparent_mix}, {"visible_gradient", visible_gradient},
        {"lift", lift},
        {"recorded_batches", recorded_batches}, {"partition_history", partition_history},
        {"sample_integrity", sample_integrity}, {"record_rejection", record_rejection},
        {"width_profiles", width_profiles}, {"layouts", layouts}, {"sprite_cells", sprite_cells}};
    return cases;
}

void write_acceptance_matrix(std::ostream& out) {
    // U unverified, M missing operation, B blocked at an earlier step.
    // The GUI row depends on the medium. Missing entry points block all media.
    struct Gap { std::string_view id, missing, stages; };
    constexpr Gap media[] = {
        {"illustration", "mask,editable_reopen,delivery_compare", "UMUMMMBU"},
        {"comic_webtoon", "pages,panels,dialogue,tone,bleed,split", "MMBMMMBM"},
        {"animation", "cuts,timeline,cel_refs,exposure,inbetweens,sequence_export", "MMBMMMBM"},
        {"pixel_art", "indexed_save,reopen,frame_export", "MMBMMMBM"}};
    constexpr Gap routes[] = {
        {"gui_pen", "device_run_unverified", {}}, {"cli", "executable_missing", "MBBBBBBB"},
        {"mcp", "list_and_call_missing", "MBBBBBBB"},
        {"handoff", "shared_document_route_missing", "MBBBBBBB"}};
    out << "medium\troute\tresult\tcreate\tedit\tinspect\tcorrect\tsave\treopen\treedit\texport"
           "\tmedia_gaps\troute_gap\n";
    for (auto m : media) for (auto r : routes) {
        out << m.id << '\t' << r.id << "\tGAP";
        for (char state : r.stages.empty() ? m.stages : r.stages) out << '\t' << state;
        out << '\t' << m.missing << '\t' << r.missing << '\n';
    }
}
} // namespace slopigment::studio::qa
