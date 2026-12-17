// SPDX-License-Identifier: Apache-2.0
#include "modules/desktop/module.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <exception>
#include <iostream>
#include <vector>

namespace slopigment::studio::desktop {
namespace {
Action tap(Workspace& w, Control control) {
    const auto r = w.layout().bounds(control);
    CHECK(r.visible());
    return w.press(r.x + r.width / 2, r.y + r.height / 2);
}

bool overlap(Rect a, Rect b) {
    return a.visible() && b.visible()
        && a.x < b.x + b.width && b.x < a.x + a.width
        && a.y < b.y + b.height && b.y < a.y + a.height;
}

void check_layout(const Workspace& w) {
    const auto& l = w.layout();
    const auto [width, height, dpi] = l.viewport;
    CHECK(l.canvas().width >= width - width / 2);
    CHECK(l.dot_px > 0 && l.text_px * 96 >= 16 * dpi && l.focus_px > 0);
    CHECK(!l.hit_test(-1, 0) && !l.hit_test(0, height) && !l.hit_test(width, 0));
    CHECK(!l.hit_test(INT_MIN, INT_MAX));
    const std::array regions{l.tools, l.canvas(), l.inspector, l.assistant};
    std::int64_t total = 0;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        const auto r = regions[i];
        if (r == Rect{}) continue;
        CHECK(r.visible() && r.y == 0 && r.height == height);
        CHECK(r.x >= 0 && r.width <= width - r.x);
        total += r.width;
        for (std::size_t j = 0; j < i; ++j) CHECK(!overlap(r, regions[j]));
    }
    CHECK(total == width);

    int focused = 0;
    for (std::size_t i = 0; i < control_count; ++i) {
        const auto c = static_cast<Control>(i);
        const auto r = l.bounds(c);
        const auto item = w.item(c);
        CHECK(item.has_value() == r.visible());
        if (!item) {
            CHECK(r == Rect{});
            continue;
        }
        CHECK(item->focused == (w.focus() == c));
        focused += item->focused;
        const auto parent = c == Control::Canvas ? l.canvas() : c <= Control::Panels ? l.tools
                          : c <= Control::Assistant ? l.inspector : l.assistant;
        CHECK(parent.contains(r.x, r.y));
        CHECK(parent.contains(r.x + r.width - 1, r.y + r.height - 1));
        if (c != Control::Canvas) {
            CHECK(r.width * 96 >= 48 * dpi && r.height * 96 >= 48 * dpi);
            CHECK(8 * l.dot_px + 2 * l.focus_px <= std::min(r.width, r.height));
        }
        CHECK(l.hit_test(r.x, r.y) == c);
        CHECK(l.hit_test(r.x + r.width - 1, r.y + r.height - 1) == c);
        CHECK(l.hit_test(r.x + r.width, r.y) != c && l.hit_test(r.x, r.y + r.height) != c);
        for (std::size_t j = 0; j < i; ++j) CHECK(!overlap(r, l.controls[j]));
    }
    CHECK(focused == 1);
}

void geometry() {
    for (int dpi : {96, 120, 137, 144, 192, 240, 288}) {
        const Viewport view{1280 * dpi / 96, 800 * dpi / 96, dpi};
        Workspace w(view);
        CHECK(w.focus() == Control::Canvas && w.tool() == Control::Brush);
        CHECK(!w.left_handed() && !w.unread());
        for (bool expanded : {false, true}) {
            const auto normal = w.layout();
            CHECK(normal.assistant.visible() == expanded);
            CHECK(normal.canvas().width * 100 >= view.width * (expanded ? 50 : 70));
            CHECK(normal.tools.x == 0 && normal.inspector.x > normal.canvas().x);
            check_layout(w);
            CHECK(tap(w, Control::LeftHand) == Action::Handled && w.left_handed());
            check_layout(w);
            if (!expanded) {
                Workspace left(view, true);
                CHECK(left.focus() == Control::Canvas && left.layout() == w.layout());
            }
            for (std::size_t i = 0; i < control_count; ++i) {
                auto r = normal.controls[i];
                CHECK(r.visible() == (expanded || static_cast<Control>(i) <= Control::Assistant));
                if (r.visible()) r.x = view.width - r.x - r.width;
                CHECK(w.layout().controls[i] == r);
            }
            const auto mirrored = w.layout();
            CHECK(tap(w, Control::Assistant) == Action::Handled);
            CHECK(w.layout().tools == mirrored.tools && w.layout().inspector == mirrored.inspector);
            CHECK(tap(w, Control::Assistant) == Action::Handled && w.layout() == mirrored);
            CHECK(tap(w, Control::LeftHand) == Action::Handled && w.layout() == normal);
            if (!expanded) {
                CHECK(tap(w, Control::Assistant) == Action::Handled);
                CHECK(normal.canvas().width == w.layout().canvas().width + w.layout().assistant.width);
            }
        }
    }

    // While all controls fit, making a window wider must never shrink its canvas.
    for (bool left : {false, true}) {
        Workspace growing({}, left);
        for (bool open : {false, true}) {
            if (open) tap(growing, Control::Assistant);
            int previous = 0;
            for (int width = 480; width <= 1600; ++width) {
                growing.resize({width, 800});
                const auto& l = growing.layout();
                CHECK(l.assistant.visible() == open && l.canvas().width >= previous);
                previous = l.canvas().width;
                check_layout(growing);
            }
        }
    }

    Workspace w;
    tap(w, Control::Assistant);
    const auto initial = w.layout();
    for (int dpi : {48, 96, 121, 144, 192, 768}) {
        for (int width : {1, 223, 224, 479, 480, 641, 959, 960, 1280, 1921, INT_MAX}) {
            for (int height : {1, 315, 316, 401, 800, 1280, INT_MAX}) {
                w.resize({width, height, dpi});
                check_layout(w);
            }
        }
    }
    w.resize({1280, 800, 192});
    CHECK(w.layout().assistant.visible());
    w.resize({1, 1, 96});
    CHECK(w.layout().canvas() == Rect{0, 0, 1, 1});
    CHECK(w.key(Key::Next) == Action::Handled && w.focus() == Control::Canvas);
    CHECK(w.activate(Control::Assistant) == Action::Ignored);
    w.resize(initial.viewport);
    CHECK(w.layout() == initial);
    for (const auto v : {Viewport{0, 2}, Viewport{3, -1}, Viewport{4, 5, 47}, Viewport{1, 1, 769}}) {
        CHECK(rejects([&] { w.resize(v); }));
        CHECK(w.layout() == initial);
    }
}

void focus_by_key(Workspace& w, Control control) {
    for (std::size_t i = 0; i < control_count && w.focus() != control; ++i)
        CHECK(w.key(Key::Next) == Action::Handled);
    CHECK(w.focus() == control && w.item(control)->focused);
}

Action invoke(Workspace& w, Control control, bool pen) {
    if (pen) return tap(w, control);
    focus_by_key(w, control);
    return w.key(Key::Activate);
}

void keyboard_and_pen(Workspace w) {
    focus_by_key(w, Control::Canvas);
    for (const auto direction : {Key::Next, Key::Previous}) {
        for (std::size_t step = 1; step <= control_count; ++step) {
            const auto i = direction == Key::Next ? step % control_count : control_count - step;
            const auto c = static_cast<Control>(i);
            const auto item = w.item(c);
            if (!item || !item->focusable()) {
                const auto before = w.focus();
                CHECK(w.activate(c) == Action::Ignored);
                if (item) {
                    CHECK(!item->unavailable.empty() || item->role == Role::Status);
                    CHECK(tap(w, c) == Action::Ignored);
                }
                CHECK(w.focus() == before);
                continue;
            }
            CHECK(w.key(direction) == Action::Handled && w.focus() == c);
            if (c == Control::Prompt) continue; // Enter belongs to the native editor.
            Workspace pen = w, keys = w;
            const auto action = tap(pen, c);
            CHECK(action != Action::Ignored && keys.key(Key::Activate) == action);
            CHECK(pen.layout() == keys.layout() && pen.tool() == keys.tool());
            CHECK(pen.focus() == keys.focus() && pen.unread() == keys.unread());
            CHECK(pen.phase() == keys.phase() && pen.comparing() == keys.comparing());
            CHECK(pen.target() == keys.target() && pen.scope() == keys.scope());
            check_layout(keys);
        }
        CHECK(w.focus() == Control::Canvas);
    }
}

constexpr Target base{42, 0, 1};
constexpr InkEvent contact{Event::Begin, 7, {3, 5, 0, true}};
enum class Finish { Lift, Cancel, Lost };

void temporary_tools() {
    struct Binding { Key key; Control tool; };
    const Binding bindings[]{{Key::Hand, Control::Hand}, {Key::Picker, Control::Picker},
                             {Key::TemporaryEraser, Control::Eraser}};
    Workspace w;
    CHECK(w.set_target(base));
    CHECK(w.pen_button(Control::Send, true) == Action::Ignored);
    for (const auto original : {Control::Brush, Control::Eraser, Control::Hand, Control::Picker}) {
        for (bool pen : {false, true}) {
            CHECK(invoke(w, original, pen) == Action::Handled && w.tool() == original);
            for (auto [key, tool] : bindings) {
                const auto hold = [&](bool down) {
                    return pen ? w.pen_button(tool, down) : w.key(key, down);
                };
                CHECK(hold(true) == Action::Handled && w.tool() == tool);
                CHECK(w.focus() == Control::Canvas && w.item(tool)->checked);
                CHECK(w.item(tool)->state() == u8"一時選択中");
                CHECK(hold(true) == Action::Ignored);
                CHECK((pen ? w.key(key, false) : w.pen_button(tool, false)) == Action::Ignored);
                if (tool == Control::Eraser) {
                    CHECK(w.route(contact));
                    CHECK(hold(false) == Action::Handled && w.tool() == tool);
                    CHECK(hold(false) == Action::Ignored);
                    CHECK(w.route({Event::End, 7, {}}));
                } else {
                    CHECK(!w.route(contact) && !w.drawing());
                    CHECK(hold(false) == Action::Handled);
                }
                CHECK(w.tool() == original && w.item(original)->state() == u8"選択中");
                CHECK(hold(true) == Action::Handled && !w.capture_lost());
                CHECK(w.tool() == original && hold(false) == Action::Ignored);
            }
        }
    }
    CHECK(w.key(Key::Brush) == Action::Handled && w.key(Key::Hand) == Action::Handled);
    CHECK(w.key(Key::Escape) == Action::Handled && w.tool() == Control::Brush);
    CHECK(w.key(Key::Hand, false) == Action::Ignored);
    w.set_history(true, true);
    tap(w, Control::Assistant);
    tap(w, Control::Prompt);
    for (auto key : {Key::Brush, Key::Eraser, Key::TemporaryEraser, Key::Picker, Key::Hand,
                     Key::Activate, Key::Undo, Key::Redo, Key::Compare, Key::Recover, Key::Reject})
        CHECK(w.key(key) == Action::Ignored);
    CHECK(w.pen_button(Control::Hand, true) == Action::Ignored);
    CHECK(w.focus() == Control::Prompt && w.tool() == Control::Brush);
    CHECK(tap(w, Control::Picker) == Action::Handled);
    w.resize({480, 316});
    CHECK(!w.item(Control::Picker) && w.item(Control::Canvas)->state() == u8"スポイト");
    check_layout(w);
}

SendScope draft(Purpose purpose = Purpose::Edit) {
    SendScope scope{17, base, purpose, u8"試験先甲", u8"モデル乙"};
    if (purpose != Purpose::Consult) scope.region = Rect{1, 2, 8, 5};
    return scope;
}

void scope_checks() {
    Workspace w;
    CHECK(!w.scope() && w.phase() == Phase::Idle && !w.prepare(draft(), 13, 9));
    CHECK(w.set_target(base));
    tap(w, Control::Assistant);
    CHECK(tap(w, Control::Send) == Action::Ignored && tap(w, Control::Scope) == Action::Ignored);
    auto request = draft();
    CHECK(w.prepare(request, 13, 9));
    request.destination.clear();
    CHECK(w.scope() == draft());
    const auto summary = w.scope()->summary();
    for (auto part : {u8"編集", u8"試験先甲", u8"モデル乙", u8"文書 42", u8"版 0", u8"層 1",
                      u8"左 1", u8"上 2", u8"幅 8", u8"高さ 5"})
        CHECK(summary.find(part) != summary.npos);
    CHECK(tap(w, Control::Scope) == Action::Handled && w.item(Control::Send)->enabled());
    focus_by_key(w, Control::Send);
    CHECK(w.prepare(draft(), 13, 9) && w.item(Control::Send)->focused);
    CHECK(!w.item(Control::Send)->enabled() && w.key(Key::Activate) == Action::Ignored);
    CHECK(tap(w, Control::Scope) == Action::Handled && w.route(contact));
    CHECK(w.phase() == Phase::Draft && tap(w, Control::Send) == Action::Ignored);
    CHECK(w.route({Event::Cancel, 7, {}}) && !w.item(Control::Send)->enabled());
    for (int field = 0; field < 5; ++field) {
        auto changed = draft();
        CHECK(w.prepare(changed, 13, 9));
        CHECK(tap(w, Control::Scope) == Action::Handled && w.item(Control::Send)->enabled());
        switch (field) {
        case 0: ++changed.request; break;
        case 1: changed.destination = u8"試験先丙"; break;
        case 2: changed.model = u8"モデル丁"; break;
        case 3: changed.purpose = Purpose::Annotate; break;
        case 4: ++changed.region->x; break;
        }
        CHECK(w.prepare(changed, 13, 9) && w.scope() == changed);
        CHECK(!w.item(Control::Scope)->checked && tap(w, Control::Send) == Action::Ignored);
    }
    for (Target changed : {Target{43, 0, 1}, Target{42, 1, 1}, Target{42, 0, 2}}) {
        CHECK(tap(w, Control::Scope) == Action::Handled);
        CHECK(w.set_target(changed) && w.phase() == Phase::Draft);
        CHECK(tap(w, Control::Scope) == Action::Ignored && tap(w, Control::Send) == Action::Ignored);
        CHECK(w.set_target(base) && !w.item(Control::Send)->enabled());
    }
    for (auto dismiss : {Control::Prompt, Control::Canvas, Control::Assistant, Control::Panels}) {
        CHECK(tap(w, Control::Scope) == Action::Handled);
        CHECK(tap(w, dismiss) == Action::Handled);
        if (!w.item(Control::Scope)) CHECK(tap(w, dismiss) == Action::Handled);
        CHECK(w.phase() == Phase::Draft && tap(w, Control::Send) == Action::Ignored);
    }
    CHECK(tap(w, Control::Cancel) == Action::Handled && w.phase() == Phase::Cancelled);
    const auto invalid = [&](SendScope bad) {
        CHECK(w.prepare(draft(), 13, 9));
        CHECK(tap(w, Control::Scope) == Action::Handled);
        CHECK(!w.prepare(bad, 13, 9) && !w.scope());
        CHECK(!w.item(Control::Send)->enabled() && tap(w, Control::Send) == Action::Ignored);
    };
    invalid(request);
    request = draft();
    request.request = 0;
    invalid(request);
    request = draft();
    ++request.target.layer;
    invalid(request);
    request = draft();
    request.purpose = static_cast<Purpose>(-1);
    invalid(request);
    request = draft();
    request.model.assign(129, u8'x');
    invalid(request);
    request.model = u8"   ";
    invalid(request);
    request.model = u8"a\nb";
    invalid(request);
    request = draft();
    request.region.reset();
    invalid(request);
    request.purpose = Purpose::Annotate;
    invalid(request);
    CHECK(!w.prepare(draft(), INT_MIN, 9));
    for (auto r : {Rect{-1, 0, 1, 1}, Rect{0, 0, 1, 0}, Rect{12, 8, 2, 1},
                   Rect{0, 1, 1, INT_MAX}, Rect{INT_MAX, 0, 1, 1}}) {
        request.region = r;
        invalid(request);
    }
    request.region = Rect{12, 8, 1, 1};
    CHECK(w.prepare(request, 13, 9));
    CHECK(w.scope()->summary().starts_with(u8"注釈"));
    CHECK(w.prepare(draft(Purpose::Consult), 13, 9));
    CHECK(w.scope()->summary().ends_with(u8"文章のみ"));
}

Workspace running(bool pen, Purpose purpose = Purpose::Edit, bool left = false) {
    Workspace w({1920, 1200, 144}, left);
    CHECK(w.set_target(base));
    CHECK(invoke(w, Control::Assistant, pen) == Action::Handled);
    CHECK(w.prepare(draft(purpose), 13, 9));
    CHECK(w.item(Control::Scope)->role == Role::CheckBox && !w.item(Control::Scope)->checked);
    CHECK(!w.item(Control::Send)->enabled() && w.item(Control::Progress)->role == Role::Status);
    CHECK(!w.report(17, Report::Ready));
    keyboard_and_pen(w);
    CHECK(invoke(w, Control::Scope, pen) == Action::Handled);
    CHECK(w.phase() == Phase::Confirmed && w.item(Control::Scope)->state() == u8"確認済み");
    CHECK(w.item(Control::Send)->enabled());
    keyboard_and_pen(w);
    CHECK(invoke(w, Control::Send, pen) == Action::Send);
    CHECK(w.phase() == Phase::Running && !w.item(Control::Progress)->percent);
    CHECK(w.focus() == Control::Canvas && tap(w, Control::Send) == Action::Ignored);
    CHECK(!w.prepare(draft(), 13, 9) && w.scope() == draft(purpose));
    return w;
}

void progress_and_recovery(bool pen) {
    auto w = running(pen);
    keyboard_and_pen(w);
    CHECK(tap(w, Control::Prompt) == Action::Handled);
    const auto layout = w.layout();
    CHECK(w.report(17, Report::Progress, 0) && w.item(Control::Progress)->percent == 0);
    CHECK(w.report(17, Report::Progress, 63));
    for (auto bad : {-1, 62, 101, INT_MAX}) CHECK(!w.report(17, Report::Progress, bad));
    CHECK(!w.report(18, Report::Ready) && !w.report(17, Report::Applied));
    CHECK(w.item(Control::Progress)->percent == 63 && w.item(Control::Assistant)->percent == 63);
    CHECK(w.report(17, Report::Interrupted) && w.phase() == Phase::Interrupted);
    CHECK(w.focus() == Control::Prompt && w.layout() == layout && !w.unread());
    CHECK(w.item(Control::Recover)->enabled() && !w.item(Control::Send)->enabled());
    CHECK(!w.report(17, Report::Ready) && w.key(Key::Recover) == Action::Ignored);
    CHECK(w.key(Key::Escape) == Action::Handled);
    keyboard_and_pen(w);
    CHECK(invoke(w, Control::Recover, pen) == Action::Recover && w.scope() == draft());
    CHECK(w.phase() == Phase::Recovering && w.key(Key::Recover) == Action::Ignored);
    CHECK(!w.report(17, Report::Progress, 62) && w.phase() == Phase::Recovering);
    CHECK(w.report(17, Report::Progress, 63) && w.phase() == Phase::Running);
    CHECK(w.key(Key::Panels) == Action::Handled && !w.item(Control::Progress));
    CHECK(w.report(17, Report::Progress, 100) && w.phase() == Phase::Running);
    CHECK(w.item(Control::Panels)->percent == 100 && !w.unread());
    CHECK(w.report(17, Report::Interrupted));
    CHECK(w.item(Control::Panels)->badge() == u8"応答なし・照合できます");
    CHECK(w.key(Key::Recover) == Action::Ignored && tap(w, Control::Panels) == Action::Handled);
    CHECK(w.key(Key::Recover) == Action::Recover && !w.item(Control::Recover)->enabled());
    keyboard_and_pen(w);
    auto cancelled = w;
    CHECK(invoke(cancelled, Control::Cancel, pen) == Action::Cancel);
    CHECK(cancelled.phase() == Phase::Cancelled && !cancelled.report(17, Report::Ready));
    CHECK(!cancelled.prepare(draft(), 13, 9) && !cancelled.unread());
    auto next = draft();
    ++next.request;
    CHECK(cancelled.prepare(next, 13, 9) && tap(cancelled, Control::Scope) == Action::Handled);
    CHECK(tap(cancelled, Control::Send) == Action::Send);
    CHECK(!cancelled.report(17, Report::Progress, 1) && !cancelled.report(17, Report::Ready));
    CHECK(cancelled.report(18, Report::Failed) && cancelled.phase() == Phase::Failed);
    CHECK(cancelled.item(Control::Progress)->state() == u8"処理失敗");
    CHECK(!cancelled.report(18, Report::Ready) && !cancelled.item(Control::Send)->enabled());
    CHECK(w.report(17, Report::Interrupted) && w.key(Key::Recover) == Action::Recover);
    CHECK(w.report(17, Report::Ready) && w.phase() == Phase::Ready && !w.comparing());
    CHECK(w.unread() && !w.report(17, Report::Interrupted) && w.focus() == Control::Canvas);
}

void restored_job(bool pen) {
    Workspace w;
    CHECK(w.set_target({43, 0, 1}) && !w.restore(draft(), 13, 9));
    w.set_history(true, true);
    CHECK(w.set_target({42, 1, 1}) && !w.item(Control::Undo)->enabled());
    CHECK(!w.restore(draft(), 13, 9, 101) && !w.restore(draft(), 4, 2));
    const auto closed = w.layout();
    CHECK(w.restore(draft(), 13, 9, 100) && w.phase() == Phase::Interrupted);
    CHECK(!w.restore(draft(), 13, 9) && !w.report(17, Report::Ready));
    CHECK(w.layout() == closed && w.focus() == Control::Canvas && !w.item(Control::Scope));
    CHECK(w.item(Control::Assistant)->percent == 100 && !w.comparing());
    CHECK(invoke(w, Control::Assistant, pen) == Action::Handled);
    CHECK(tap(w, Control::Send) == Action::Ignored);
    CHECK(invoke(w, Control::Recover, pen) == Action::Recover && w.scope() == draft());
    focus_by_key(w, Control::Cancel);
    auto failed = w;
    CHECK(failed.report(17, Report::Failed));
    CHECK(failed.item(Control::Cancel)->focused && !failed.item(Control::Cancel)->enabled());
    CHECK(failed.key(Key::Activate) == Action::Ignored && failed.key(Key::Next) == Action::Handled);
    CHECK(failed.focus() == Control::Results);
    CHECK(w.report(17, Report::Ready) && w.focus() == Control::Cancel);
    CHECK(invoke(w, Control::Compare, pen) == Action::Compare);
    CHECK(!w.item(Control::Accept)->enabled() && w.key(Key::Reject) == Action::Reject);
}

void comparison(bool pen, Purpose purpose, bool left) {
    auto w = running(pen, purpose, left);
    tap(w, Control::Prompt);
    CHECK(w.report(17, Report::Ready) && !w.report(17, Report::Ready));
    CHECK(w.focus() == Control::Prompt && w.unread() && !w.comparing());
    CHECK(w.key(Key::Compare) == Action::Ignored && w.key(Key::Reject) == Action::Ignored);
    CHECK(tap(w, Control::Accept) == Action::Ignored && !w.item(Control::Accept)->enabled());
    CHECK(w.key(Key::Escape) == Action::Handled);
    keyboard_and_pen(w);
    if (purpose == Purpose::Consult) {
        CHECK(w.key(Key::Compare) == Action::Ignored && tap(w, Control::Compare) == Action::Ignored);
        CHECK(invoke(w, Control::Results, pen) == Action::ReviewResults && !w.unread());
    } else {
        CHECK(w.item(Control::Compare)->role == Role::Toggle);
        for (bool proposed : {true, false, true}) {
            CHECK(invoke(w, Control::Compare, pen) == Action::Compare);
            CHECK(w.comparing() == proposed && w.item(Control::Compare)->checked == proposed);
            CHECK(w.item(Control::Compare)->state() == (proposed ? u8"提案を表示" : u8"原画を表示"));
            CHECK(!w.unread() && w.item(Control::Accept)->enabled() == proposed);
            CHECK(w.target() == base && !w.item(Control::Undo)->enabled());
        }
        keyboard_and_pen(w);
        auto drawing = w;
        CHECK(drawing.item(Control::Accept)->enabled() && drawing.route(contact));
        CHECK(!drawing.comparing() && drawing.focus() == Control::Canvas);
        CHECK(tap(drawing, Control::Accept) == Action::Ignored);
        CHECK(drawing.route({Event::End, 7, {}}) && !drawing.item(Control::Accept)->enabled());
        CHECK(drawing.key(Key::Compare) == Action::Compare && drawing.item(Control::Accept)->enabled());
        for (Target target : {Target{43, 0, 1}, Target{42, 1, 1}, Target{42, 0, 2}, base}) {
            auto stale = w;
            CHECK(stale.set_target(target, target == base) && !stale.comparing());
            if (target.document == base.document && target.layer == base.layer) {
                CHECK(stale.key(Key::Compare) == Action::Compare);
                if (target == base) CHECK(stale.item(Control::Layers)->state() == u8"ロック中");
                else CHECK(stale.item(Control::Compare)->state() == u8"旧版の提案を表示");
            } else CHECK(stale.key(Key::Compare) == Action::Ignored);
            CHECK(tap(stale, Control::Accept) == Action::Ignored);
            CHECK(!stale.item(Control::Accept)->unavailable.empty());
            CHECK(stale.key(Key::Reject) == Action::Reject);
        }
        auto failed = w;
        CHECK(invoke(failed, Control::Accept, pen) == Action::Accept && !failed.comparing());
        CHECK(!failed.report(18, Report::Applied) && failed.report(17, Report::ApplyFailed));
        CHECK(failed.phase() == Phase::Ready && tap(failed, Control::Accept) == Action::Ignored);
        CHECK(failed.key(Key::Compare) == Action::Compare && failed.item(Control::Accept)->enabled());
        tap(failed, Control::Assistant);
        CHECK(!failed.comparing() && !failed.item(Control::Accept) && !failed.item(Control::Progress));
    }
    auto cancelled = w;
    CHECK(invoke(cancelled, Control::Cancel, pen) == Action::Cancel && !cancelled.comparing());
    CHECK(cancelled.target() == base && !cancelled.item(Control::Undo)->enabled());
    CHECK(invoke(w, Control::Reject, pen) == Action::Reject && w.phase() == Phase::Rejected);
    CHECK(w.focus() == Control::Canvas && !w.comparing() && w.target() == base);
    CHECK(!w.report(17, Report::Ready) && w.key(Key::Compare) == Action::Ignored);
    CHECK(w.key(Key::Reject) == Action::Ignored && w.key(Key::Undo) == Action::Ignored);
}

void apply_and_undo(bool pen) {
    auto w = running(pen);
    LayerModel layers(13, 9);
    CHECK(layers.selected_id() == base.layer);
    layers.selected_canvas().dab({4, 4, 23000, true}, 2);
    const auto pixels = [&] {
        std::array<std::uint16_t, 13 * 9> result{};
        std::size_t i = 0;
        for (int y = 0; y < layers.height(); ++y)
            for (int x = 0; x < layers.width(); ++x) result[i++] = layers.sample_gray(x, y);
        return result;
    };
    const auto original = pixels();
    CHECK(w.report(17, Report::Ready));
    CHECK(invoke(w, Control::Compare, pen) == Action::Compare);
    CHECK(invoke(w, Control::Accept, pen) == Action::Accept && w.phase() == Phase::Applying);
    CHECK(tap(w, Control::Accept) == Action::Ignored && !w.item(Control::Undo)->enabled());
    CHECK(!w.report(17, Report::Ready) && !w.report(17, Report::Progress, 100));

    // A synchronous test host consumes just the accepted layer and its inverse.
    const auto added = layers.create_layer();
    layers.selected_canvas().dab({5, 4, 45000, true}, 1);
    layers.select_layer(base.layer);
    CHECK(w.report(17, Report::Applied) && !w.report(17, Report::Applied));
    CHECK(w.phase() == Phase::Applied && !w.comparing() && pixels() != original);
    CHECK(w.item(Control::Progress)->state() == u8"採用済み");
    CHECK(layers.layer_count() == 3 && w.set_target({42, 1, base.layer}));
    w.set_history(true, false);
    CHECK(w.item(Control::Undo)->enabled() && !w.item(Control::Redo)->enabled());
    CHECK((pen ? tap(w, Control::Undo) : w.key(Key::Undo)) == Action::Undo);
    layers.delete_layer(added);
    CHECK(w.set_target({42, 2, base.layer}));
    w.set_history(false, true);
    CHECK(layers.layer_count() == 2 && layers.selected_id() == base.layer && pixels() == original);
    CHECK(w.key(Key::Undo) == Action::Ignored && tap(w, Control::Undo) == Action::Ignored);
    CHECK(w.key(Key::Redo) == Action::Redo && tap(w, Control::Accept) == Action::Ignored);
}

void contact_during_job() {
    const auto active = running(true);
    for (auto update : {Report::Ready, Report::Interrupted, Report::Failed}) {
        for (auto finish : {Finish::Lift, Finish::Cancel, Finish::Lost}) {
            auto w = active;
            w.set_history(true, true);
            CHECK(w.pen_button(Control::Eraser, true) == Action::Handled);
            CHECK(w.route(contact));
            const auto before = w.layout();
            w.resize({800, 1280, 120});
            CHECK(w.route({Event::Move, 7, {5, 5, 30000, true}}));
            CHECK(w.report(17, Report::Progress, 47));
            CHECK(w.route({Event::Move, 7, {8, 5, 0, true}}));
            CHECK(w.pen_button(Control::Eraser, false) == Action::Handled);
            CHECK(w.report(17, update));
            CHECK(!w.route({Event::Begin, 99, {2, 1, 65535, true}}));
            CHECK(!w.route({Event::End, 99, {}}) && w.drawing());
            CHECK(!w.prepare(draft(), 13, 9) && !w.set_target({42, 1, 1}));
            for (auto c : {Control::Brush, Control::Scope, Control::Send, Control::Recover, Control::Cancel,
                           Control::Compare, Control::Reject, Control::Accept, Control::Undo, Control::Redo}) {
                CHECK(!w.item(c)->enabled() && tap(w, c) == Action::Ignored);
            }
            for (auto k : {Key::Next, Key::Escape, Key::Picker, Key::Undo, Key::Compare,
                           Key::Reject, Key::Recover}) CHECK(w.key(k) == Action::Ignored);
            CHECK(w.focus() == Control::Canvas && w.owner() == 7 && w.tool() == Control::Eraser);
            CHECK(w.target() == base && w.layout() == before && !w.comparing());
            CHECK(w.route({Event::Move, 7, {10, 5, 64000, true}}));
            if (finish == Finish::Lost) {
                const auto lost = w.capture_lost();
                CHECK(lost && lost->event == Event::Cancel);
            } else CHECK(w.route({finish == Finish::Lift ? Event::End : Event::Cancel, 7, {}}));
            CHECK(!w.capture_lost() && !w.drawing() && w.tool() == Control::Brush);
            CHECK(w.layout().viewport == Viewport{800, 1280, 120} && w.item(Control::Undo)->enabled());
            CHECK(!w.item(Control::Accept)->enabled());
            CHECK(w.route({Event::Begin, 99, {0, 0, 1, true}}));
            CHECK(!w.route({Event::End, 7, {}}) && w.owner() == 99);
            CHECK(w.route({Event::End, 99, {}}));
        }
    }
}

void presentation() {
    Workspace w;
    CHECK(tap(w, Control::Undo) == Action::Ignored && tap(w, Control::Redo) == Action::Ignored);
    w.set_history(true, true);
    keyboard_and_pen(w);
    CHECK(w.press(0, 0) == Action::Ignored && !w.item(Control::Count));
    CHECK(w.activate(Control::Count) == Action::Ignored);
    CHECK(w.key(static_cast<Key>(-1)) == Action::Ignored && w.focus() == Control::Canvas);
    CHECK(w.item(Control::Canvas)->role == Role::Surface && w.item(Control::Canvas)->state().empty());
    CHECK(w.item(Control::LeftHand)->state() == u8"右利き");
    CHECK(w.item(Control::Assistant)->state() == u8"折りたたみ中");
    CHECK(w.item(Control::Eraser)->state() == u8"未選択");
    CHECK(w.key(Key::Eraser) == Action::Handled && w.tool() == Control::Eraser);
    CHECK(w.item(Control::Eraser)->state() == u8"選択中" && !w.item(Control::Brush)->checked);
    CHECK(w.key(Key::Brush) == Action::Handled && w.tool() == Control::Brush);
    CHECK(w.item(Control::Brush)->fill() == Palette::cyan && Palette::cyan == 0x65e4f5);
    CHECK(w.item(Control::Eraser)->fill() == Palette::paper && Palette::paper == 0xffffff);
    CHECK(tap(w, Control::Size) == Action::AdjustSize);
    CHECK(tap(w, Control::Undo) == Action::Undo && tap(w, Control::Redo) == Action::Redo);
    CHECK(tap(w, Control::Color) == Action::ChooseColor);
    CHECK(tap(w, Control::Navigator) == Action::Navigate);
    CHECK(tap(w, Control::Layers) == Action::ChooseLayer);
    CHECK(w.item(Control::Layers)->role == Role::Button);
    const auto closed = w.layout();
    const auto name = w.item(Control::Assistant)->name;
    w.result_arrived();
    CHECK(w.focus() == Control::Layers && w.layout() == closed);
    CHECK(w.item(Control::Assistant)->unread && !w.item(Control::Assistant)->expanded);
    CHECK(w.item(Control::Assistant)->name == name && w.item(Control::Assistant)->badge() == u8"未読");
    CHECK(tap(w, Control::LeftHand) == Action::Handled);
    CHECK(w.item(Control::LeftHand)->state() == u8"左利き");
    tap(w, Control::Assistant);
    CHECK(w.item(Control::Assistant)->state() == u8"展開中" && w.unread());
    for (std::size_t i = 0; i < control_count; ++i) {
        const auto a = w.item(static_cast<Control>(i)).value();
        CHECK(std::any_of(a.name.begin(), a.name.end(), [](char8_t ch) { return ch >= 0xe0; }));
        CHECK(a.glyph != Glyph{});
        for (std::size_t j = 0; j < i; ++j) {
            const auto b = w.item(static_cast<Control>(j)).value();
            CHECK(a.name != b.name && a.glyph != b.glyph);
        }
    }
    keyboard_and_pen(w);
    const auto open = w.layout();
    CHECK(tap(w, Control::Results) == Action::ReviewResults && !w.unread());
    CHECK(tap(w, Control::Prompt) == Action::Handled);
    CHECK(w.item(Control::Prompt)->role == Role::TextField);
    w.result_arrived();
    for (const auto key : {Key::Brush, Key::Eraser, Key::Panels, Key::Activate})
        CHECK(w.key(key) == Action::Ignored);
    CHECK(w.focus() == Control::Prompt && w.layout() == open && w.tool() == Control::Brush);
    CHECK(w.key(Key::Escape) == Action::Handled && w.focus() == Control::Canvas);
    CHECK(w.key(Key::Panels) == Action::Handled);
    CHECK(w.layout().canvas().width > open.canvas().width);
    CHECK(!w.item(Control::Prompt) && !w.item(Control::Layers) && w.item(Control::Panels)->unread);
    keyboard_and_pen(w);
    CHECK(tap(w, Control::Panels) == Action::Handled && w.layout() == open);
    CHECK(w.item(Control::Results)->unread && tap(w, Control::Results) == Action::ReviewResults);
    CHECK(!w.unread() && w.item(Control::Assistant)->badge().empty());
    tap(w, Control::Prompt);
    w.resize({400, 800});
    CHECK(!w.item(Control::Prompt) && w.focus() == Control::Canvas);
    w.resize(open.viewport);
    CHECK(w.layout() == open && w.focus() == Control::Canvas);
}

void interruptions() {
    const InkEvent begin{Event::Begin, 0, {3, 4, 0, true}};
    const Target active{1, 0, 2};
    for (const auto finish : {Finish::Lift, Finish::Cancel, Finish::Lost}) {
        Workspace w;
        CHECK(!w.route(begin) && !w.capture_lost());
        CHECK(!w.set_target({0, 0, 1}) && !w.set_target({1, 0, 0}));
        CHECK(w.set_target(active));
        tap(w, Control::Assistant);
        tap(w, Control::Prompt);
        const auto original = w.layout();
        CHECK(!w.route({Event::Begin, 9, {3, 4, 65535, false}}));
        CHECK(w.focus() == Control::Prompt && !w.drawing());
        CHECK(w.route(begin) && w.drawing() && w.owner() == 0);
        CHECK(!w.route(begin) && !w.route({Event::Move, 0, {2, 3, 0, false}}));
        CHECK(!w.route({static_cast<Event>(-1), 0, {}}) && w.drawing());
        const Viewport portrait{801, 1281, 120};
        w.resize({1, 1, 96});
        w.resize(portrait);
        CHECK(rejects([&] { w.resize({2, 3, 0}); }));
        for (auto kind : {Event::Begin, Event::Move, Event::End, Event::Cancel}) {
            CHECK(!w.route({kind, UINT32_MAX, {4, 5, 32000, true}}));
            w.result_arrived();
            CHECK(tap(w, Control::Assistant) == Action::Ignored);
            CHECK(tap(w, Control::Results) == Action::Ignored && w.unread());
            CHECK(tap(w, Control::LeftHand) == Action::Ignored);
            CHECK(w.key(Key::Eraser) == Action::Ignored && w.tool() == Control::Brush);
            CHECK(w.key(Key::Panels) == Action::Ignored && w.key(Key::Next) == Action::Ignored);
            CHECK(!w.set_target({1, 1, 3}) && w.target() == active);
            CHECK(w.owner() == 0 && w.focus() == Control::Canvas && w.layout() == original);
        }
        CHECK(w.route({Event::Move, 0, {8, 8, 1234, true}}));
        if (finish == Finish::Lost) {
            const auto lost = w.capture_lost();
            CHECK(lost && lost->event == Event::Cancel && lost->pointer == 0);
        } else {
            CHECK(w.route({finish == Finish::Lift ? Event::End : Event::Cancel, 0, {}}));
        }
        CHECK(!w.drawing() && !w.capture_lost() && !w.route({Event::End, 0, {}}));
        CHECK(w.layout().viewport == portrait && w.layout().assistant.visible());
        CHECK(w.unread() && w.focus() == Control::Canvas);
        check_layout(w);
        const auto paper = w.layout().canvas();
        CHECK(w.press(paper.x, paper.y) == Action::Handled);
        CHECK(w.route({Event::Begin, UINT32_MAX, {0, 0, 65535, true}}));
        CHECK(!w.route({Event::Cancel, 0, {}}));
        CHECK(w.route({Event::End, UINT32_MAX, {}}));
    }
}

enum class Notice { None, Inbox, Job };

auto replay(bool expanded, bool left, Notice notice, bool cancel) {
    Workspace w({1600, 1000, 120});
    LayerModel layers(64, 32);
    const Target target{7, 11, layers.create_layer()};
    CHECK(w.set_target(target));
    if (left) tap(w, Control::LeftHand);
    if (expanded || notice == Notice::Job) tap(w, Control::Assistant);
    if (notice == Notice::Job) {
        auto scope = draft();
        scope.target = target;
        CHECK(w.prepare(scope, 64, 32));
        CHECK(tap(w, Control::Scope) == Action::Handled && tap(w, Control::Send) == Action::Send);
        if (!expanded) tap(w, Control::Assistant);
    }
    const auto layout = w.layout();
    auto& canvas = layers.selected_canvas();
    canvas.dab({10, 10, 30000, true}, 2);
    const auto pixels = [&] {
        std::array<std::uint16_t, 64 * 32> values{};
        std::size_t i = 0;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) values[i++] = canvas.alpha(x, y);
        return values;
    };
    const auto before = pixels();
    Stroke stroke(canvas, Brush{2, 1});
    for (int x = 0; x < 64; ++x) {
        const InkEvent e{x == 0 ? Event::Begin : Event::Move, 12,
                         {x, x / 2, static_cast<std::uint16_t>(2000 + x * 950), true}};
        CHECK(w.route(e));
        stroke.append(e.sample);
        if (notice == Notice::Inbox) w.result_arrived();
        if (notice == Notice::Job) {
            if (x < 32) CHECK(w.report(17, Report::Progress, 3 * x));
            else CHECK(w.report(17, Report::Ready) == (x == 32));
        }
        CHECK(w.drawing() && w.owner() == e.pointer && w.layout() == layout);
        CHECK(w.focus() == Control::Canvas && w.tool() == Control::Brush);
        CHECK(w.target() == target && layers.selected_id() == target.layer);
        CHECK(w.unread() == (notice == Notice::Inbox || (notice == Notice::Job && x >= 32)));
    }
    CHECK(pixels() != before);
    CHECK(w.route({cancel ? Event::Cancel : Event::End, 12, {}}));
    if (cancel) stroke.cancel();
    else stroke.finish();
    CHECK(!w.drawing() && w.unread() == (notice != Notice::None) && w.layout() == layout);
    CHECK(w.focus() == Control::Canvas && w.target() == target);
    CHECK((pixels() == before) == cancel);
    return pixels();
}

using Frame = std::vector<std::uint32_t>;
constexpr std::uint32_t untouched = 0xabcdefff;

Frame frame(const Workspace& w) {
    const auto v = w.layout().viewport;
    Frame pixels(static_cast<std::size_t>(v.width) * static_cast<std::size_t>(v.height), untouched);
    CHECK(w.render(pixels));
    return pixels;
}

void buffer_limits() {
    Workspace w({480, 316});
    tap(w, Control::Assistant);
    Frame guarded(480 * 316 + 3, untouched);
    const auto tail = std::span{guarded}.subspan(1);
    CHECK(!w.render({}) && !w.render(tail.first(480 * 316 - 1)));
    for (auto size : {Viewport{65536, 65536}, Viewport{INT_MAX, INT_MAX}}) {
        Workspace huge(size);
        CHECK(!huge.render(tail, Paper::Preserve));
    }
    CHECK(std::all_of(guarded.begin(), guarded.end(), [](auto p) { return p == untouched; }));
    CHECK(w.render(tail));
    CHECK(guarded.front() == untouched && tail[480 * 316] == untouched && tail.back() == untouched);
    CHECK(std::ranges::equal(tail.first(480 * 316), frame(w)));
    CHECK(frame(Workspace({1, 1, 768})) == Frame{Palette::paper});
}

void check_frame(const Workspace& w, bool expect_labels = false) {
    check_layout(w);
    const auto& l = w.layout();
    const auto canvas = l.canvas();
    const auto pixels = frame(w);
    Frame retained(pixels.size());
    // Non-white content reveals even a white button intruding on the paper.
    const auto pattern = [](std::size_t i) { return 0x370000u | static_cast<std::uint32_t>(i & 0xffffu); };
    for (std::size_t i = 0; i < retained.size(); ++i) retained[i] = pattern(i);
    CHECK(w.render(retained, Paper::Preserve));
    std::size_t pos = 0;
    for (int y = 0; y < l.viewport.height; ++y) {
        for (int x = 0; x < l.viewport.width; ++x, ++pos) {
            if (canvas.contains(x, y)) {
                CHECK(pixels[pos] == Palette::paper);
                CHECK(retained[pos] == pattern(pos));
            } else {
                CHECK(retained[pos] == pixels[pos]);
                const auto p = pixels[pos];
                CHECK(p == Palette::paper || p == Palette::cyan || p == Palette::panel || p == Palette::ink);
            }
        }
    }
    CHECK(w.render(retained) && retained == pixels);

    const auto at = [&](int x, int y) {
        return pixels[static_cast<std::size_t>(y * l.viewport.width + x)];
    };
    for (std::size_t i = 1; i < control_count; ++i) {
        const auto c = static_cast<Control>(i);
        const auto item = w.item(c);
        if (!item) continue;
        const auto r = l.bounds(c);
        CHECK(at(r.x, r.y) == (item->focused ? Palette::ink : item->fill()));
        const int side = 8 * l.dot_px;
        const int top = r.y + (r.height - side) / 2;
        const auto matches = [&](int left) {
            for (int y = 0; y < side; ++y) {
                const auto row = item->glyph[static_cast<std::size_t>(y / l.dot_px)];
                for (int x = 0; x < side; ++x) {
                    const auto bit = row & (0x80 >> (x / l.dot_px));
                    if (at(left + x, top + y) != (bit ? Palette::ink : item->fill())) return false;
                }
            }
            return l.hit_test(left, top) == c && l.hit_test(left + side - 1, top + side - 1) == c;
        };
        const int margin = (r.height - side) / 2;
        if (expect_labels) {
            CHECK(matches(r.x + margin));
            bool text = false;
            for (int y = top; y < top + side; ++y)
                for (int x = r.x + r.height; x < r.x + r.width - margin; ++x)
                    text |= at(x, y) == Palette::ink;
            CHECK(text);
        } else {
            CHECK(matches(r.x + margin) || matches(r.x + (r.width - side) / 2));
        }
    }
}

void visual_layout() {
    for (bool left : {false, true}) {
        for (int dpi : {96, 120, 137, 144, 192}) {
            Workspace w({1280 * dpi / 96, 800 * dpi / 96, dpi}, left);
            CHECK(w.set_target(base));
            const auto original = frame(w);
            tap(w, Control::Assistant);
            check_frame(w, true);
            tap(w, Control::Assistant);
            CHECK(w.key(Key::Panels) == Action::Handled);
            check_frame(w);
            CHECK(w.key(Key::Panels) == Action::Handled && frame(w) == original);
        }
        Workspace narrow({}, left);
        tap(narrow, Control::Assistant);
        for (auto v : {Viewport{480, 316}, Viewport{479, 316}, Viewport{224, 316},
                       Viewport{223, 316}, Viewport{480, 315}, Viewport{1, 17}}) {
            narrow.resize(v);
            check_frame(narrow);
        }
    }
}

// Discard all hue and brightness differences between the three light colors.
std::vector<bool> ink_mask(const Workspace& w, Control c) {
    const auto r = w.layout().bounds(c);
    CHECK(r.visible());
    const auto pixels = frame(w);
    std::vector<bool> mask;
    for (int y = r.y; y < r.y + r.height; ++y)
        for (int x = r.x; x < r.x + r.width; ++x)
            mask.push_back(pixels[static_cast<std::size_t>(y * w.layout().viewport.width + x)] == Palette::ink);
    return mask;
}

void marks(Viewport view, bool left) {
    Workspace w(view, left);
    CHECK(w.set_target(base) && w.key(Key::Eraser) == Action::Handled);
    w.set_history(true, false);
    // Each change must affect its own pixels, also when applied together.
    const auto independent = [&](Control c, auto first, auto second) {
        auto a = w, b = w, both = w;
        first(a);
        second(b);
        first(both);
        second(both);
        const auto initial = ink_mask(w, c), one = ink_mask(a, c), two = ink_mask(b, c);
        const auto combined = ink_mask(both, c);
        CHECK(one != initial && two != initial);
        CHECK(one.size() == initial.size() && two.size() == initial.size() && combined.size() == initial.size());
        for (std::size_t i = 0; i < initial.size(); ++i) {
            CHECK(one[i] == initial[i] || two[i] == initial[i]);
            CHECK(combined[i] == (one[i] != initial[i] ? one[i] : two[i]));
        }
    };
    const auto brush = [](Workspace& s) { CHECK(s.key(Key::Brush) == Action::Handled); };
    const auto begin = [](Workspace& s) { CHECK(s.route(contact)); };
    const auto unread = [](Workspace& s) { s.result_arrived(); };
    independent(Control::Brush, brush, [](Workspace& s) { focus_by_key(s, Control::Brush); });
    independent(Control::Brush, brush, begin);
    independent(Control::Undo, [](Workspace& s) { focus_by_key(s, Control::Undo); },
                [](Workspace& s) { s.set_history(false, false); });
    independent(Control::Assistant, unread, [](Workspace& s) { focus_by_key(s, Control::Assistant); });
    independent(Control::Assistant, unread, begin);
    independent(Control::Assistant, unread, [](Workspace& s) {
        tap(s, Control::Assistant);
        CHECK(s.key(Key::Escape) == Action::Handled);
    });
}

void visual_status() {
    for (bool left : {false, true})
        for (int dpi : {96, 144})
            for (auto v : {Viewport{480, 316}, Viewport{1280, 800}})
                marks({v.width * dpi / 96, v.height * dpi / 96, dpi}, left);

    auto w = running(true);
    const auto layer = ink_mask(w, Control::Layers);
    CHECK(w.set_target({42, 0, 2}) && ink_mask(w, Control::Layers) != layer);
    CHECK(w.set_target(base, true) && ink_mask(w, Control::Layers) != layer);
    CHECK(w.set_target(base) && ink_mask(w, Control::Layers) == layer);
    const auto progress = [](Workspace& s, Control c) {
        auto previous = std::ranges::count(ink_mask(s, c), true);
        for (int percent : {0, 1, 47, 99, 100}) {
            CHECK(s.report(17, Report::Progress, percent));
            const auto count = std::ranges::count(ink_mask(s, c), true);
            CHECK(count > previous);
            previous = count;
        }
    };
    auto small = w;
    small.resize({480, 316});
    auto closed = small, tucked = small;
    tap(closed, Control::Assistant);
    tap(tucked, Control::Panels);
    progress(small, Control::Progress);
    progress(closed, Control::Assistant);
    progress(tucked, Control::Panels);
    progress(w, Control::Progress);
    CHECK(w.report(17, Report::Ready));
    for (int dpi : {48, 49, 55, 56, 59, 60, 65, 71, 72, 75, 76, 99, 100, 101, 102, 103, 104, 107, 108}) {
        w.resize({540 * dpi / 96, 360 * dpi / 96, dpi});
        CHECK(w.layout().assistant.visible());
        check_frame(w);
    }
}

void layer_numbers() {
    constexpr LayerId repeated = 12'345'678'901'234'567'890ULL;
    constexpr LayerId middle = repeated + 1'000'000'000; // only the eleventh digit changes
    for (bool left : {false, true}) {
        for (int dpi : {96, 144}) {
            // Layer button widths of 176 and 262 px fit two rows of ten digits exactly.
            const int exact = dpi == 96 ? 1200 : 1796;
            const int compact = 480 * dpi / 96;
            for (int width : {1280 * dpi / 96, exact, exact - 1, compact}) {
                Workspace w({width, 800 * dpi / 96, dpi}, left);
                const auto mask = [&](LayerId id) {
                    CHECK(w.set_target({1, 0, id}));
                    return ink_mask(w, Control::Layers);
                };
                const auto first = mask(1);
                CHECK((first != mask(2)) == (width != compact));
                const auto large = mask(repeated);
                CHECK((large != mask(middle)) == (width >= exact));
                CHECK((mask(UINT64_MAX) != mask(UINT64_MAX - 1)) == (width >= exact));
                if (width < exact) {
                    const auto& l = w.layout();
                    const auto r = l.bounds(Control::Layers);
                    int ink = 0;
                    for (int y = (r.height + 8 * l.dot_px) / 2; y < r.height; ++y)
                        for (int x = 0; x < r.width; ++x)
                            ink += large[static_cast<std::size_t>(y * r.width + x)];
                    CHECK(ink == 3 * l.focus_px * l.focus_px);
                }
                CHECK(w.set_target({1, 0, repeated}, true));
                CHECK(ink_mask(w, Control::Layers) != large);
                check_frame(w);
            }
        }
    }
}

void rendering_during_capture(Control indicator) {
    auto active = running(true);
    active.resize({480, 316});
    if (indicator != Control::Progress) tap(active, indicator);
    for (auto finish : {Finish::Lift, Finish::Cancel, Finish::Lost}) {
        auto w = active;
        CHECK(w.route(contact));
        const auto held = w.layout();
        const auto before = frame(w);
        w.resize({901, 700, 120});
        CHECK(w.route({Event::Move, 7, {4, 5, 0, true}}));
        CHECK(!w.route({Event::End, 9, {}}) && frame(w) == before);
        CHECK(w.report(17, Report::Ready));
        const auto after = frame(w);
        CHECK(w.owner() == 7 && w.target() == base && w.focus() == Control::Canvas);
        CHECK(w.layout() == held && w.unread() && !w.comparing() && before != after);
        for (int y = 0; y < held.viewport.height; ++y)
            for (int x = 0; x < held.viewport.width; ++x) {
                const auto i = static_cast<std::size_t>(y * held.viewport.width + x);
                if (before[i] == after[i]) continue;
                const auto c = held.hit_test(x, y);
                CHECK(c == indicator || (indicator == Control::Progress &&
                      (c == Control::Assistant || c == Control::Results)));
            }
        check_frame(w);
        if (finish == Finish::Lost) CHECK(w.capture_lost());
        else CHECK(w.route({finish == Finish::Lift ? Event::End : Event::Cancel, 7, {}}));
        CHECK(!w.drawing() && w.layout().viewport == Viewport{901, 700, 120});
        check_frame(w);
    }
}
} // namespace

void run_tests() {
    buffer_limits();
    visual_layout();
    visual_status();
    layer_numbers();
    for (auto indicator : {Control::Progress, Control::Assistant, Control::Panels})
        rendering_during_capture(indicator);
    geometry();
    presentation();
    temporary_tools();
    scope_checks();
    for (bool pen : {false, true}) {
        progress_and_recovery(pen);
        restored_job(pen);
        apply_and_undo(pen);
        for (bool left : {false, true})
            for (auto purpose : {Purpose::Consult, Purpose::Annotate, Purpose::Edit})
                comparison(pen, purpose, left);
    }
    contact_during_job();
    interruptions();
    for (bool open : {false, true})
        for (bool left : {false, true})
            for (bool cancel : {false, true}) {
                const auto baseline = replay(open, left, Notice::None, cancel);
                CHECK(replay(open, left, Notice::Inbox, cancel) == baseline);
                CHECK(replay(open, left, Notice::Job, cancel) == baseline);
            }
}
} // namespace slopigment::studio::desktop

int main() {
    try {
        slopigment::studio::desktop::run_tests();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
