// SPDX-License-Identifier: Apache-2.0
#include "modules/input/module.hpp"
#include "test_support.hpp"
#include <array>
#include <climits>
#include <cmath>
#include <deque>
#include <utility>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::input;

namespace {
PointerInput pen(Action action, std::optional<unsigned> pressure, int x = 6, int y = 8) {
    return {Source::Pen, 0, action, x, y, true, true, pressure};
}

void expect(std::optional<InkEvent> output, Event event, const PointerInput& point,
            unsigned pressure = 0) {
    CHECK(output && output->event == event && output->pointer == point.pointer);
    const auto& sample = output->sample;
    CHECK(sample.x == point.x && sample.y == point.y);
    CHECK(sample.pressure == pressure);
    CHECK(sample.contact == (event == Event::Begin || event == Event::Move));
}

void proximity_and_contact() {
    InputFilter filter;
    auto hover = pen(Action::Update, 1024);
    hover.contact = false;
    CHECK(!filter.process(hover));
    hover.action = Action::Down; // side button alone
    CHECK(!filter.process(hover));
    auto outside = pen(Action::Down, 1024);
    outside.in_range = false;
    CHECK(!filter.process(outside));
    CHECK(!filter.process(pen(Action::Update, 1024)));
    CHECK(!filter.busy());

    const auto down = pen(Action::Down, 1024);
    expect(filter.process(down), Event::Begin, down, 65535);
    CHECK(!filter.process(down));
    hover.action = Action::Update;
    hover.x = 42;
    expect(filter.process(hover), Event::End, down);
    CHECK(!filter.process(hover) && !filter.busy());
}

void missing_and_zero() {
    InputFilter filter;
    CHECK(!filter.process(pen(Action::Down, 0)) && filter.busy());
    CHECK(!filter.process(pen(Action::Update, std::nullopt)));
    CHECK(!filter.process(pen(Action::Update, 0)));
    const auto light = pen(Action::Update, 1, 10, 12);
    expect(filter.process(light), Event::Begin, light, 64);
    const auto zero = pen(Action::Update, 0, 20);
    const auto missing = pen(Action::Update, std::nullopt, 21);
    expect(filter.process(zero), Event::Move, zero, 0);
    expect(filter.process(missing), Event::Move, missing, 0);
    const auto next = pen(Action::Update, 512, 30, 11);
    expect(filter.process(next), Event::Move, next, 32768);
    expect(filter.process(next), Event::Move, next, 32768);
    const auto pause = pen(Action::Update, 0, 40);
    expect(filter.process(pause), Event::Move, pause, 0);
    expect(filter.process(pen(Action::Up, 1024)), Event::End, next);

    const auto unsupported = pen(Action::Down, std::nullopt);
    expect(filter.process(unsupported), Event::Begin, unsupported, 65535);
    const auto move = pen(Action::Update, std::nullopt, 8);
    expect(filter.process(move), Event::Move, move, 65535);
    expect(filter.process(light), Event::Move, light, 64);
    expect(filter.process(move), Event::Move, move, 0);
    expect(filter.cancel(), Event::Cancel, light);

    auto gap = pen(Action::Down, std::nullopt);
    gap.pressure_expected = true;
    CHECK(!filter.process(gap) && filter.busy());
    CHECK(!filter.process(move));
    expect(filter.process(light), Event::Begin, light, 64);
    expect(filter.cancel(), Event::Cancel, light);
}

void pressure_curves() {
    const PressureCurve custom{{128, 416, 832}};
    const PressureCurve invalid{{128, 129, 832}};
    PressureCurve fixed;
    fixed.fixed = true;
    for (const auto curve : {PressureCurve{}, custom, invalid, fixed}) {
        InputFilter filter(curve);
        CHECK(!filter.process(pen(Action::Down, 0)));
        for (unsigned raw = 1; raw <= 1024; ++raw) {
            const int x = static_cast<int>(raw);
            const auto point = pen(Action::Update, raw, x, 1024 - x);
            const auto expected = std::lround(curve.apply(raw) * 65535.0 / 1024.0);
            expect(filter.process(point), raw == 1 ? Event::Begin : Event::Move, point,
                   static_cast<unsigned>(expected));
        }
        const auto large = pen(Action::Update, UINT_MAX);
        expect(filter.process(large), Event::Move, large, 65535);
        expect(filter.cancel(), Event::Cancel, large);
    }
    InputFilter filter(custom);
    const auto down = pen(Action::Down, 416);
    expect(filter.process(down), Event::Begin, down, 32768);
    expect(filter.cancel(), Event::Cancel, down);
}

void ownership_and_mouse() {
    InputFilter filter;
    auto other = pen(Action::Down, 1024);
    other.pointer = UINT32_MAX;
    PointerInput mouse{Source::Mouse, 0, Action::Down, 3, 4, false, true, 0};
    auto promoted = mouse;
    promoted.source = Source::PromotedMouse;
    auto ignore = [&](PointerInput input) {
        const auto busy = filter.busy();
        for (auto action : {Action::Down, Action::Update, Action::Up, Action::Cancel}) {
            input.action = action;
            CHECK(!filter.process(input) && filter.busy() == busy);
        }
    };
    ignore(promoted);
    CHECK(!filter.process(pen(Action::Down, 0)));
    const auto tip = pen(Action::Update, 1024);
    for (auto event : {Event::Begin, Event::Move}) {
        ignore(other);
        ignore(mouse);
        ignore(promoted);
        expect(filter.process(tip), event, tip, 65535);
    }
    expect(filter.process(pen(Action::Up, 0)), Event::End, tip);
    ignore(promoted);

    mouse.contact = false;
    CHECK(!filter.process(mouse) && !filter.busy());
    mouse.contact = true;
    expect(filter.process(mouse), Event::Begin, mouse, 65535);
    ignore(promoted);
    ignore(tip);
    mouse.action = Action::Update;
    mouse.x = 7;
    expect(filter.process(mouse), Event::Move, mouse, 65535);
    mouse.action = Action::Up;
    expect(filter.process(mouse), Event::End, mouse);
    expect(filter.process(other), Event::Begin, other, 65535);
    expect(filter.cancel(), Event::Cancel, other);
}

void termination_and_reuse() {
    auto loss = pen(Action::Update, 1024);
    loss.in_range = false;
    auto lift = pen(Action::Update, std::nullopt);
    lift.contact = false;
    auto up = pen(Action::Up, 1024);
    up.in_range = false;
    auto cancelled = pen(Action::Cancel, 1024);
    cancelled.contact = false;
    const std::pair<PointerInput, Event> endings[]{
        {loss, Event::Cancel}, {lift, Event::End}, {up, Event::End}, {cancelled, Event::Cancel}
    };
    for (const auto& [stop, expected] : endings) {
        InputFilter filter;
        CHECK(!filter.process(pen(Action::Down, 0)));
        CHECK(!filter.process(stop) && !filter.busy());
        CHECK(!filter.process(pen(Action::Update, 1)));
        const auto start = pen(Action::Down, 1024, 20, 21);
        expect(filter.process(start), Event::Begin, start, 65535);
        expect(filter.process(stop), expected, start);
        CHECK(!filter.process(stop) && !filter.busy());
        CHECK(!filter.process(pen(Action::Update, 1)));
        CHECK(!filter.process(pen(Action::Down, 0)) && filter.busy());
        CHECK(!filter.cancel() && !filter.busy());
        expect(filter.process(start), Event::Begin, start, 65535);
        expect(filter.cancel(), Event::Cancel, start);
        CHECK(!filter.cancel() && !filter.busy());
    }
}

void cancel_restores_pixels() {
    Canvas canvas(132, 16);
    Stroke stroke(canvas, {2});
    InputFilter filter;
    auto feed = [&](PointerInput input) {
        if (auto ink = filter.process(input)) {
            switch (ink->event) {
            case Event::Begin:
            case Event::Move:
                if (ink->sample.pressure) stroke.append(ink->sample);
                break;
            case Event::End: stroke.finish(); break;
            case Event::Cancel: stroke.cancel(); break;
            }
        }
    };
    feed(pen(Action::Down, 256));
    feed(pen(Action::Up, 1024, 126));
    CHECK(!stroke.active() && canvas.alpha(6, 8) == 16384 && canvas.alpha(126, 8) == 0);
    const auto before = canvas;
    feed(pen(Action::Down, 0));
    feed(pen(Action::Update, 1024));
    feed(pen(Action::Update, 1024, 129));
    feed(pen(Action::Update, 0));
    CHECK(stroke.active() && canvas.alpha(6, 8) == 65535 && canvas.alpha(129, 8) == 65535);
    CHECK(canvas.tile_count() > before.tile_count());
    feed(pen(Action::Cancel, 1024));
    CHECK(!stroke.active() && canvas.tile_count() == before.tile_count());
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 132; ++x)
            CHECK(canvas.alpha(x, y) == before.alpha(x, y));
}

constexpr TrialDevice tablet{1, 7};

void line(TrialSession& session, std::optional<unsigned> raw, int y = 10, unsigned count = 5) {
    for (unsigned i = 0; i < count; ++i)
        session.process(tablet, pen(i ? Action::Update : Action::Down, raw,
                                    8 + static_cast<int>(i) * 10, y));
    session.process(tablet, pen(Action::Up, 1024));
}

void same_pixels(const Canvas& first, const Canvas& second,
                 int width = TrialPreview::width, int height = TrialPreview::height) {
    CHECK(first.tile_count() == second.tile_count());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            CHECK(first.alpha(x, y) == second.alpha(x, y));
}

PointerInput numbered(Action action, PacketStamp stamp,
                      std::optional<unsigned> pressure = 512, int x = 6) {
    auto p = pen(action, pressure, x);
    p.stamp = stamp;
    return p;
}

void ignored(InputFilter& filter, const PointerInput& p) {
    const bool busy = filter.busy();
    const auto result = filter.process_detailed(p);
    CHECK(result.status == InputStatus::Ignored && !result.ink && filter.busy() == busy);
}

void mixed_sources_and_disconnect() {
    InputFilter filter;
    auto noise = [&] {
        for (auto source : {Source::Touch, Source::PromotedMouse, static_cast<Source>(99)}) {
            for (auto pointer : {0u, UINT32_MAX}) {
                for (auto action : {Action::Down, Action::Update, Action::Up,
                                    Action::Cancel, Action::Disconnect}) {
                    auto p = numbered(action, {1, 1, 99}, 1024);
                    p.source = source;
                    p.pointer = pointer;
                    ignored(filter, p);
                }
            }
        }
    };
    noise();
    auto unplug = numbered(Action::Disconnect, {1});
    unplug.pointer = UINT32_MAX; // removal reports the connection, not the tip
    auto wait = numbered(Action::Down, {1, 1, 1}, std::nullopt);
    wait.pressure_expected = true;
    const auto pending = filter.process_detailed(wait);
    CHECK(!pending.ink && pending.status == InputStatus::MissingPressure && filter.busy());
    noise();
    ignored(filter, numbered(Action::Disconnect, {2}));
    CHECK(!filter.process(unplug) && !filter.busy());
    ignored(filter, unplug);
    ignored(filter, numbered(Action::Down, {1, 2, 1}));
    ignored(filter, numbered(Action::Update, {2, 1, 1}));
    ignored(filter, numbered(Action::Down, {2, 1, 1}));

    const auto fresh = numbered(Action::Down, {3, 1, 1}, 1);
    expect(filter.process(fresh), Event::Begin, fresh, 64);
    noise();
    ignored(filter, unplug);
    auto mouse = numbered(Action::Down, {3, 1, 1});
    mouse.source = Source::Mouse;
    ignored(filter, mouse);
    const auto move = numbered(Action::Update, {3, 1, 2}, 512, 12);
    expect(filter.process(move), Event::Move, move, 32768);
    unplug.stamp.connection = 3;
    expect(filter.process(unplug), Event::Cancel, move);
    CHECK(!filter.busy());
    noise();
    ignored(filter, mouse); // replay of a Down rejected while the pen owned the page
    mouse.stamp.contact = 2;
    expect(filter.process(mouse), Event::Begin, mouse, 65535);
    ignored(filter, unplug);
    unplug.source = Source::Mouse;
    expect(filter.process(unplug), Event::Cancel, mouse);
    ignored(filter, unplug);
}

void contact_reentry() {
    auto outside = numbered(Action::Update, {7, 5, 8});
    outside.in_range = false;
    for (const auto& stop : {outside, numbered(Action::Up, {7, 5, 8}),
                             numbered(Action::Cancel, {7, 5, 8}),
                             numbered(Action::Disconnect, {7})}) {
        InputFilter filter;
        const auto down = numbered(Action::Down, {7, 5, 1});
        expect(filter.process(down), Event::Begin, down, 32768);
        ignored(filter, down);
        const auto end = stop.action == Action::Up ? Event::End : Event::Cancel;
        expect(filter.process(stop), end, down);
        CHECK(!filter.busy());
        ignored(filter, stop);
        ignored(filter, down);
        ignored(filter, numbered(Action::Update, {7, 5, 9}));

        const bool replug = stop.action == Action::Disconnect;
        PacketStamp id = replug ? PacketStamp{8, 5, 1} : PacketStamp{7, 6, 1};
        const auto next = numbered(Action::Down, id);
        expect(filter.process(next), Event::Begin, next, 32768);
        for (auto action : {Action::Down, Action::Update, Action::Up, Action::Cancel}) {
            ignored(filter, numbered(action, {7, 5, UINT64_MAX}, 0));
            ignored(filter, pen(action, 512)); // no fallback to ambiguous packets
        }
        if (replug) ignored(filter, stop);
        ignored(filter, numbered(Action::Cancel, {id.connection, id.contact, 0}));
        ignored(filter, numbered(static_cast<Action>(99), {id.connection, id.contact, 100}));
        id.sequence = 3;
        const auto stationary = numbered(Action::Update, id);
        expect(filter.process(stationary), Event::Move, stationary, 32768);
        ignored(filter, stationary);
        id.sequence = 2;
        ignored(filter, numbered(Action::Cancel, id));
        id.sequence = 4;
        const auto harder = numbered(Action::Update, id, 1024);
        expect(filter.process(harder), Event::Move, harder, 65535);
        ignored(filter, stationary);
        expect(filter.cancel(), Event::Cancel, harder);
        CHECK(!filter.cancel() && !filter.busy());
        ignored(filter, next);
    }
}

void connection_boundaries() {
    InputFilter ordered;
    ignored(ordered, numbered(Action::Disconnect, {11}));
    ignored(ordered, numbered(Action::Down, {11, 1, 1}));
    ignored(ordered, pen(Action::Down, 512));
    for (auto contact : {1u, 2u}) {
        const auto tip = numbered(Action::Down, {12, contact, 1});
        expect(ordered.process(tip), Event::Begin, tip, 32768);
        ignored(ordered, numbered(Action::Disconnect, {13}));
        expect(ordered.process(numbered(Action::Up, {12, contact, 2})), Event::End, tip);
        ignored(ordered, numbered(Action::Down, {13, contact, 1}));
    }

    InputFilter filter;
    const auto old = pen(Action::Down, 512);
    expect(filter.process(old), Event::Begin, old, 32768);
    ignored(filter, numbered(Action::Disconnect, {0, 1, 1}));
    ignored(filter, numbered(Action::Cancel, {0, 0, 1}));
    expect(filter.process(pen(Action::Disconnect, 0)), Event::Cancel, old);
    ignored(filter, old); // unnumbered replay cannot prove a reconnect
    ignored(filter, numbered(Action::Down, {1, 0, 1}));

    const auto start = numbered(Action::Down, {1, 1, 1});
    const auto competing = numbered(Action::Down, {2, 1, 1});
    expect(filter.process(start), Event::Begin, start, 32768);
    ignored(filter, competing);
    const auto live = numbered(Action::Update, {1, 1, UINT64_MAX}, 512, 90);
    expect(filter.process(live), Event::Move, live, 32768);
    ignored(filter, numbered(Action::Up, {1, 1, 1}));
    expect(filter.process(numbered(Action::Disconnect, {1})), Event::Cancel, live);
    ignored(filter, competing);
    const auto last = numbered(Action::Down, {UINT64_MAX, UINT64_MAX, 1});
    expect(filter.process(last), Event::Begin, last, 32768);
    expect(filter.process(numbered(Action::Up, {UINT64_MAX, UINT64_MAX, 2})), Event::End, last);
    ignored(filter, start);
    ignored(filter, old);
}

void completion_reentry() {
    constexpr Target target{1, 1, 1};
    for (auto action : {Action::Up, Action::Disconnect}) {
        InputFilter filter;
        const auto down = numbered(Action::Down, {1, 1, 1});
        const auto ending = numbered(action, {1, 1, 2});
        expect(filter.process_detailed(down).ink, Event::Begin, down, 32768);
        const auto result = filter.process_detailed(ending);
        expect(result.ink, action == Action::Up ? Event::End : Event::Cancel, down);
        CHECK(result.completion && !filter.complete(0));
        const PacketStamp id = action == Action::Up ? PacketStamp{1, 2, 1} : PacketStamp{2, 1, 1};
        const auto next = numbered(Action::Down, id, 512, 40);
        const auto move = numbered(Action::Update, {id.connection, id.contact, 2}, 1, 55);
        for (const auto& p : {next, move, ending}) {
            const auto nested = filter.process_detailed(p);
            CHECK(nested.status == InputStatus::Busy && !nested.ink && !nested.completion);
            CHECK(!filter.cancel() && !filter.process(p));
            CHECK(check_proposal(target, target, filter.busy()) == Verdict::Busy);
        }
        CHECK(filter.complete(result.completion) && !filter.busy());
        CHECK(!filter.complete(result.completion));
        expect(filter.process_detailed(next).ink, Event::Begin, next, 32768);
        ignored(filter, ending);
        expect(filter.process_detailed(move).ink, Event::Move, move, 64);
        ignored(filter, next);
        ignored(filter, move);
        const auto finish = numbered(Action::Up, {id.connection, id.contact, 3});
        const auto second = filter.process_detailed(finish);
        expect(second.ink, Event::End, move);
        CHECK(!filter.complete(result.completion) && filter.busy());
        CHECK(filter.complete(second.completion) && !filter.busy());
        CHECK(!filter.process_detailed(numbered(Action::Down, {3, 1, 1}, 0)).ink);
        const auto dry = filter.process_detailed(numbered(Action::Disconnect, {3}));
        CHECK(!dry.ink && filter.busy() && filter.complete(dry.completion) && !filter.busy());
    }
}

void segment_restoration() {
    constexpr Target target{1, 1, 1};
    constexpr int width = 132, height = 16;
    Canvas before(width, height);
    before.dab({6, 8, 10000, true}, 2);
    auto continuous = before;
    Stroke control(continuous, {2});
    control.append({6, 8, 32768, true});
    control.append({50, 8, 32768, true});
    control.finish();

    enum class Middle { Zero, Missing, BridgeMissing, OtherPen, Touch };
    for (auto middle : {Middle::Zero, Middle::Missing, Middle::BridgeMissing,
                        Middle::OtherPen, Middle::Touch}) {
        InputFilter filter;
        auto canvas = before;
        std::deque<Stroke> segments;
        bool start = true;
        // Model a receiver that keeps each segment until the contact finishes.
        auto feed = [&](const PointerInput& p) {
            const auto r = filter.process_detailed(p);
            if (!r.ink) return r;
            if (middle == Middle::BridgeMissing && r.status == InputStatus::MissingPressure)
                return r; // comparison policy for one temporary dropout
            const auto& e = *r.ink;
            if (e.event == Event::Cancel) {
                CHECK(check_proposal(target, target, filter.busy()) == Verdict::Busy);
                for (auto it = segments.rbegin(); it != segments.rend(); ++it) it->cancel();
                CHECK(filter.complete(r.completion));
            } else if (!e.sample.pressure) {
                CHECK(e.event == Event::Move && e.sample.contact);
                start = true;
            } else {
                CHECK(e.event == (segments.empty() ? Event::Begin : Event::Move));
                if (start) segments.emplace_back(canvas, Brush{2});
                segments.back().append(e.sample);
                start = false;
            }
            return r;
        };
        const auto wait = feed(numbered(Action::Down, {2, 3, 1}, 0));
        CHECK(wait.status == InputStatus::ZeroPressure && !wait.ink);
        CHECK(check_proposal(target, target, filter.busy()) == Verdict::Busy);
        const auto left = numbered(Action::Update, {2, 3, 2});
        expect(feed(left).ink, Event::Begin, left, 32768);
        ignored(filter, left);
        auto mid = numbered(Action::Update, {2, 3, 3}, 0, 30);
        const bool missing = middle == Middle::Missing || middle == Middle::BridgeMissing;
        if (missing) mid.pressure.reset();
        if (middle == Middle::OtherPen) ++mid.pointer;
        if (middle == Middle::Touch) mid.source = Source::Touch;
        const auto result = feed(mid);
        if (middle == Middle::OtherPen || middle == Middle::Touch) {
            CHECK(result.status == InputStatus::Ignored && !result.ink);
        } else {
            CHECK(result.status == (missing ? InputStatus::MissingPressure : InputStatus::ZeroPressure));
            expect(result.ink, Event::Move, mid, 0);
        }
        ignored(filter, mid);
        CHECK(canvas.alpha(30, 8) == 0);
        CHECK(check_proposal(target, target, filter.busy()) == Verdict::Busy);
        const auto right = numbered(Action::Update, {2, 3, 4}, 512, 50);
        expect(feed(right).ink, Event::Move, right, 32768);
        CHECK(canvas.alpha(6, 8) > 32768 && canvas.alpha(50, 8) == 32768);
        if (middle == Middle::Zero || middle == Middle::Missing)
            CHECK(canvas.alpha(30, 8) == 0 && segments.size() == 2);
        else
            same_pixels(canvas, continuous, width, height);

        feed(numbered(Action::Update, {2, 3, 5}, 0));
        feed(numbered(Action::Update, {2, 3, 6}, 512, 6));
        const auto edge = numbered(Action::Update, {2, 3, 7}, 512, 129);
        feed(edge);
        CHECK(canvas.tile_count() > before.tile_count());
        feed(numbered(Action::Update, {2, 3, 8}, 0, 90));
        const auto lost = numbered(Action::Disconnect, {2});
        expect(feed(lost).ink, Event::Cancel, edge);
        ignored(filter, lost);
        CHECK(!filter.busy() && check_proposal(target, target, filter.busy()) == Verdict::Ready);
        same_pixels(canvas, before, width, height);
    }
}

void trial_replays() {
    TrialSession trial(tablet);
    CHECK(trial.choose_fixed() && trial.accept());
    trial.reset();
    auto repeat = [&](PointerInput p) {
        trial.process(tablet, p);
        trial.process(tablet, p);
        p.source = Source::Touch;
        trial.process(tablet, p);
    };
    for (std::uint64_t contact : {1u, 2u}) {
        const auto start = numbered(Action::Down, {1, contact, 1}, 150);
        repeat(start);
        for (std::uint64_t seq = 2; seq <= contact + 3; ++seq)
            repeat(numbered(Action::Update, {1, contact, seq}, 150));
        repeat(numbered(Action::Up, {1, contact, 6}));
        repeat(start);
        CHECK(!trial.busy() && trial.lines() == contact - 1);
        if (contact == 1) CHECK(trial.status() == TrialStatus::ShortLine);
    }
    CHECK(trial.diagnostics().samples == 9 && trial.diagnostics().contacts == 2);
    const auto before = trial.preview();
    repeat(numbered(Action::Down, {1, 3, 1}, 500, 10));
    repeat(numbered(Action::Update, {1, 3, 2}, 0, 50));
    repeat(numbered(Action::Update, {1, 3, 3}, 500, 110));
    auto unplug = numbered(Action::Disconnect, {1});
    unplug.pointer = 90;
    trial.process({2, tablet.method}, unplug);
    repeat(numbered(Action::Disconnect, {2}));
    CHECK(trial.busy() && trial.preview().raw.alpha(110, 8) > 0);
    repeat(unplug);
    repeat(numbered(Action::Down, {1, 4, 1}));
    CHECK(!trial.busy() && trial.lines() == 1 && trial.current().fixed);
    const auto after = trial.preview();
    same_pixels(before.raw, after.raw);
    same_pixels(before.adjusted, after.adjusted);
    repeat(numbered(Action::Down, {3, 1, 1}));
    repeat(unplug);
    repeat(numbered(Action::Cancel, {1, 1, 100}));
    CHECK(trial.busy() && trial.diagnostics().samples == 13);
    trial.reset();
    repeat(numbered(Action::Down, {3, 1, 1}));
    CHECK(!trial.busy() && trial.diagnostics().samples == 0);
    CHECK(trial.choose_default());
    repeat(numbered(Action::Disconnect, {3}));
    trial.reset();
    repeat(numbered(Action::Down, {3, 2, 1}));
    CHECK(!trial.busy() && trial.current().fixed);
    repeat(numbered(Action::Down, {4, 1, 1}));
    CHECK(trial.busy() && trial.diagnostics().samples == 1);
    constexpr TrialDevice alternate{tablet.token, 9};
    trial.change_device(alternate);
    trial.process(alternate, numbered(Action::Down, {5, 1, 1}));
    repeat(numbered(Action::Disconnect, {5}));
    CHECK(trial.busy() && !trial.current().fixed && trial.diagnostics().samples == 1);
    trial.change_device(tablet);
    repeat(numbered(Action::Down, {4, 1, 1}));
    CHECK(!trial.busy() && trial.current().fixed && !trial.diagnostics().samples);
    repeat(numbered(Action::Down, {6, 1, 1}));
    CHECK(trial.busy() && trial.diagnostics().contacts == 1);
}

void trial_input() {
    TrialSession session(tablet);
    auto down = pen(Action::Down, 1024);
    down.contact = false;
    session.process(tablet, down);
    down.contact = true;
    down.in_range = false;
    session.process(tablet, down);
    session.process(tablet, pen(Action::Down, 1, -1));
    session.process(tablet, pen(Action::Down, 1, 0, INT_MIN));
    session.process(tablet, pen(Action::Down, 1, 0, TrialPreview::height));
    session.process(tablet, pen(Action::Update, 1024));
    for (auto source : {Source::Mouse, Source::PromotedMouse}) {
        auto other = pen(Action::Down, 1024);
        other.source = source;
        session.process(tablet, other);
    }
    CHECK(!session.busy() && session.diagnostics().contacts == 0);
    CHECK(session.diagnostics().samples == 0 && session.preview().raw.tile_count() == 0);

    session.process(tablet, pen(Action::Down, 0));
    CHECK(session.busy() && !session.accept() && !session.choose_fixed() && !session.choose_default());
    session.process(tablet, pen(Action::Down, 1024));
    for (auto action : {Action::Down, Action::Update, Action::Up, Action::Cancel}) {
        auto other = pen(action, 1024);
        other.pointer = UINT32_MAX;
        session.process(tablet, other);
        other.pointer = 0;
        other.source = Source::PromotedMouse;
        session.process(tablet, other);
    }
    CHECK(session.busy() && session.diagnostics().samples == 1);
    CHECK(!session.diagnostics().intermediate);
    session.process(tablet, pen(Action::Update, 1, 53));
    const auto live = session.preview();
    CHECK(live.raw.alpha(6, 8) == 0 && live.raw.alpha(53, 8) == 64);
    CHECK(live.adjusted.alpha(53, 8) == 64);
    auto lift = pen(Action::Update, 1024);
    lift.contact = false;
    session.process(tablet, lift);
    CHECK(!session.busy() && session.status() == TrialStatus::ShortLine);
    const auto report = session.diagnostics();
    CHECK(report.source == Source::Pen && report.method == tablet.method);
    CHECK(report.contacts == 1 && report.samples == 2 && report.intermediate);

    const int right = TrialPreview::width - 1, bottom = TrialPreview::height - 1;
    session.process(tablet, pen(Action::Down, UINT_MAX, right, bottom));
    CHECK(session.preview().raw.alpha(right, bottom) == 65535);
    session.process(tablet, pen(Action::Update, 1024, INT_MIN, INT_MAX));
    CHECK(!session.busy() && session.preview().raw.tile_count() == 0);
}

void trial_measurement() {
    TrialSession session(tablet);
    CHECK(!session.candidate() && !session.accept());
    line(session, 0);
    CHECK(session.status() == TrialStatus::ZeroOnly && !session.accept());
    session.process(tablet, pen(Action::Down, 0));
    for (int i = 0; i < 5; ++i) session.process(tablet, pen(Action::Update, 1024));
    session.process(tablet, pen(Action::Up, 0));
    CHECK(session.status() == TrialStatus::EndpointsOnly && !session.accept());
    CHECK(!session.diagnostics().intermediate);
    line(session, 165, 10, 4);
    CHECK(session.lines() == 0 && session.status() == TrialStatus::ShortLine);
    line(session, 165);
    CHECK(session.lines() == 1 && !session.candidate());
    for (auto value : {165u, 196u}) {
        line(session, value, 30);
        CHECK(session.lines() == 1 && session.status() == TrialStatus::LowRange);
        CHECK(!session.accept() && session.preview().raw.alpha(8, 10) > 0);
    }
    line(session, 197, 30);
    CHECK(session.lines() == 2 && !session.accept());
    // A binary third stroke has a plausible median despite no intermediate reading.
    session.process(tablet, pen(Action::Down, 0));
    for (int i = 0; i < 6; ++i) session.process(tablet, pen(Action::Update, 1024));
    session.process(tablet, pen(Action::Up, 0));
    CHECK(session.lines() == 2 && session.status() == TrialStatus::EndpointsOnly);
    CHECK(!session.accept() && session.preview().raw.alpha(6, 8) == 65535);
    line(session, UINT_MAX, 57);
    CHECK(session.lines() == 2 && !session.candidate());
    session.process(tablet, pen(Action::Down, 734, 200));
    session.process(tablet, pen(Action::Update, std::nullopt, 200));
    for (int i = 0; i < 5; ++i) session.process(tablet, pen(Action::Update, 734, 200));
    session.process(tablet, pen(Action::Up, 0));
    CHECK(session.lines() == 2 && session.status() == TrialStatus::Missing && !session.accept());
    CHECK(session.preview().raw.alpha(200, 8) > 0);
    line(session, 734, 60);
    CHECK(session.lines() == 3 && session.status() == TrialStatus::Ready);
    CHECK(session.candidate() && session.candidate()->points == std::array{165u, 197u, 734u});
    CHECK(session.preview().raw.alpha(200, 8) == 0);
    session.reset();
    CHECK(!session.accept() && session.lines() == 0 && !session.busy());
    CHECK(session.preview().raw.tile_count() == 0);
}

void trial_comparison() {
    TrialSession session(tablet);
    const PressureCurve expected{{132, 438, 841}};
    const unsigned readings[3][5] = {
        {150, 1, 132, 110, 950}, {465, 438, 20, 837, 319}, {1024, 777, 901, 841, 800}
    };
    Canvas raw(TrialPreview::width, TrialPreview::height);
    Canvas adjusted(TrialPreview::width, TrialPreview::height);
    auto alpha = [](unsigned value) {
        return static_cast<std::uint16_t>(std::lround(value * 65535.0 / 1024.0));
    };
    for (unsigned k = 0; k < 3; ++k) {
        Stroke original(raw, {2}), calibrated(adjusted, {2});
        const int y = 16 + static_cast<int>(k) * 40;
        int x = 3;
        session.process(tablet, pen(Action::Down, 0, x, y));
        for (const auto value : readings[k]) {
            x += 43;
            session.process(tablet, pen(Action::Update, value, x, y));
            original.append({x, y, alpha(value), true});
            calibrated.append({x, y, alpha(expected.apply(value)), true});
        }
        CHECK(!session.candidate() && !session.accept());
        session.process(tablet, pen(Action::Up, std::nullopt));
        CHECK(session.lines() == k + 1);
    }
    const auto view = session.preview();
    same_pixels(raw, view.raw);
    same_pixels(adjusted, view.adjusted);
    CHECK(view.curve.apply(132) == 205 && view.curve.apply(438) == 512 && view.curve.apply(841) == 922);
    for (unsigned p = 0; p <= 1024; ++p) {
        CHECK(view.curve.apply(p) == expected.apply(p));
        CHECK(session.current().apply(p) == p);
    }
    line(session, 200); // a completed candidate cannot collect a fourth line
    CHECK(session.lines() == 3 && session.diagnostics().contacts == 3);
    CHECK(session.accept() && !session.accept() && session.status() == TrialStatus::Closed);
    CHECK(!session.candidate() && session.current().points == expected.points);
    InputFilter drawing(session.current());
    const auto start = pen(Action::Down, 438);
    expect(drawing.process(start), Event::Begin, start, 32768);
    session.reset();
    line(session, 132);
    line(session, 438, 40);
    line(session, 841, 70);
    CHECK(session.candidate() && session.candidate()->points == expected.points);
    session.cancel();
    CHECK(session.current().points == expected.points && !session.accept());
    same_pixels(raw, view.raw); // the caller's comparison survives session changes
}

void trial_fallback() {
    TrialSession session(tablet);
    line(session, std::nullopt);
    CHECK(session.status() == TrialStatus::Unreported && !session.accept());
    CHECK(session.preview().adjusted.tile_count() == 0);
    CHECK(session.choose_fixed() && !session.current().fixed);
    const auto fixed = session.preview();
    CHECK(fixed.raw.tile_count() == 0 && fixed.adjusted.alpha(8, 10) == 65535);
    CHECK(fixed.curve.apply(0) == 0 && fixed.curve.apply(1) == 1024);
    session.cancel();
    CHECK(!session.accept() && !session.current().fixed);
    line(session, 150);
    CHECK(session.diagnostics().contacts == 0 && !session.choose_fixed());

    session.reset();
    auto lost = pen(Action::Down, std::nullopt);
    lost.pressure_expected = true;
    session.process(tablet, lost);
    session.process(tablet, pen(Action::Up, std::nullopt));
    CHECK(session.status() == TrialStatus::Missing && !session.accept());
    CHECK(session.choose_fixed() && session.preview().adjusted.tile_count() == 0);
    CHECK(session.accept() && session.current().fixed);
    session.reset();
    session.process(tablet, pen(Action::Down, 0));
    session.process(tablet, pen(Action::Update, 1, 88));
    const auto active = session.preview();
    CHECK(active.adjusted.alpha(6, 8) == 0 && active.adjusted.alpha(88, 8) == 65535);
    session.process(tablet, pen(Action::Up, 1));
    CHECK(session.choose_default() && session.current().fixed);
    CHECK(session.preview().adjusted.alpha(88, 8) == 64);
    CHECK(session.accept() && !session.current().fixed && session.current().apply(1) == 1);
}

void trial_cancellation() {
    TrialSession session(tablet);
    line(session, 180);
    const auto before = session.preview();
    auto lost = pen(Action::Update, 500);
    lost.in_range = false;
    for (auto stop : {pen(Action::Cancel, 1024), lost, pen(Action::Update, 90, TrialPreview::width)}) {
        session.process(tablet, pen(Action::Down, 700, 8, 10));
        session.process(tablet, pen(Action::Update, 0, 72, 10));
        session.process(tablet, pen(Action::Update, 700, 112, 10));
        session.process(tablet, pen(Action::Update, std::nullopt, 140, 10));
        session.process(tablet, pen(Action::Update, 700, 202, 10));
        const auto live = session.preview();
        CHECK(session.busy() && live.raw.alpha(8, 10) > before.raw.alpha(8, 10));
        CHECK(!live.raw.alpha(72, 10) && live.raw.alpha(112, 10));
        CHECK(!live.raw.alpha(140, 10) && live.raw.alpha(202, 10));
        session.process(tablet, stop);
        session.process(tablet, pen(Action::Update, 900));
        session.process(tablet, pen(Action::Up, 900));
        CHECK(!session.busy() && session.lines() == 1);
        const auto after = session.preview();
        same_pixels(before.raw, after.raw);
        same_pixels(before.adjusted, after.adjusted);
    }
    line(session, 500, 50);
    CHECK(session.lines() == 2);
    session.process(tablet, pen(Action::Down, 1));
    session.cancel();
    CHECK(!session.busy() && !session.lines() && !session.accept());
    CHECK(session.preview().adjusted.tile_count() == 0);
}

void trial_devices_and_isolation() {
    LayerModel work(137, 65);
    const auto first = work.selected_id();
    work.selected_canvas().dab({8, 10, 29000, true}, 3);
    const auto second = work.create_layer();
    work.selected_canvas().dab({132, 64, 55000, true}, 4);
    work.set_opacity(second, 45000);
    work.select_layer(first);
    const auto bottom = work.canvas(first), top = work.canvas(second);
    const std::array layers{work.layer_at(0), work.layer_at(1), work.layer_at(2)};

    constexpr TrialDevice other{2, tablet.method}, alternate{tablet.token, 9};
    TrialSession session(tablet);
    line(session, 151);
    line(session, 409);
    line(session, 775);
    auto view = session.preview();
    CHECK(view.raw.alpha(8, 10) != view.adjusted.alpha(8, 10));
    view.raw.dab({8, 10, 65535, true}, 2);
    CHECK(session.preview().raw.alpha(8, 10) < 65535);
    CHECK(session.accept());
    session.reset();
    line(session, 207);
    session.process(tablet, pen(Action::Down, 314));
    session.change_device(tablet);
    CHECK(session.busy() && session.lines() == 1);
    session.change_device(other);
    CHECK(!session.busy() && session.lines() == 0 && session.diagnostics().contacts == 0);
    CHECK(!session.diagnostics().intermediate && session.preview().raw.tile_count() == 0);
    CHECK(session.current().apply(151) == 151);
    line(session, 211); // the previous tablet tries to begin another line
    session.process(other, pen(Action::Down, 1));
    session.process(tablet, pen(Action::Update, 900));
    session.process(tablet, pen(Action::Cancel, 900));
    session.process(tablet, pen(Action::Up, 0));
    CHECK(session.busy() && session.diagnostics().samples == 1);
    session.process(other, pen(Action::Up, 0));
    CHECK(session.choose_fixed() && session.accept());
    session.change_device(tablet);
    CHECK(session.current().apply(151) == 205 && !session.current().fixed);
    line(session, 260);
    line(session, 606);
    line(session, 955);
    CHECK(session.candidate());
    session.change_device(alternate);
    CHECK(!session.candidate() && !session.accept() && session.diagnostics().method == alternate.method);
    CHECK(session.preview().adjusted.tile_count() == 0 && session.current().apply(151) == 151);
    session.change_device(other);
    CHECK(session.current().fixed);
    session.change_device(tablet);
    CHECK(!session.lines() && session.current().apply(151) == 205);
    line(session, 140);
    session.cancel();
    CHECK(!session.accept() && session.current().apply(151) == 205);

    CHECK(work.selected_id() == first && work.layer_count() == layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto layer = work.layer_at(i);
        CHECK(layer.id == layers[i].id && layer.visible == layers[i].visible);
        CHECK(layer.opacity == layers[i].opacity);
    }
    same_pixels(work.canvas(first), bottom, work.width(), work.height());
    same_pixels(work.canvas(second), top, work.width(), work.height());
}

void trial_limit() {
    TrialSession session(tablet);
    for (unsigned extra : {1u, 0u}) {
        session.process(tablet, pen(Action::Down, 177));
        for (unsigned i = 1; i < TrialSession::max_points_per_line + extra; ++i)
            session.process(tablet, pen(Action::Update, 177));
        session.process(tablet, pen(Action::Up, 0));
        if (extra) {
            CHECK(session.status() == TrialStatus::TooLong && !session.accept());
            CHECK(!session.lines() && !session.busy() && session.preview().raw.tile_count() == 0);
        }
    }
    CHECK(session.lines() == 1 && session.preview().raw.alpha(6, 8) > 0);
    for (bool over : {true, false}) {
        session.process(tablet, pen(Action::Down, 410, 0));
        for (int i = 1; i <= TrialSession::max_travel_per_line / 128; ++i)
            session.process(tablet, pen(Action::Update, 410, i % 2 * 128));
        CHECK(session.busy());
        if (over) session.process(tablet, pen(Action::Update, 410, 1));
        session.process(tablet, pen(Action::Up, 0));
        if (over) CHECK(session.status() == TrialStatus::TooLong && session.lines() == 1);
    }
    CHECK(session.lines() == 2 && !session.accept());
    // Isolated points with gaps cannot incur interpolation across the sheet.
    session.process(tablet, pen(Action::Down, 800, 0));
    for (int i = 0; i < 50; ++i) {
        session.process(tablet, pen(Action::Update, 0, 120));
        session.process(tablet, pen(Action::Update, 800, i % 2 * 250));
    }
    session.process(tablet, pen(Action::Up, 0));
    CHECK(session.lines() == 3 && session.status() == TrialStatus::Ready);
}
} // namespace

int main() {
    proximity_and_contact();
    missing_and_zero();
    pressure_curves();
    ownership_and_mouse();
    termination_and_reuse();
    cancel_restores_pixels();
    mixed_sources_and_disconnect();
    contact_reentry();
    connection_boundaries();
    completion_reentry();
    segment_restoration();
    trial_replays();
    trial_input();
    trial_measurement();
    trial_comparison();
    trial_fallback();
    trial_cancellation();
    trial_devices_and_isolation();
    trial_limit();
}
