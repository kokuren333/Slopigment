// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"

namespace slopigment::studio::dockui::selection::tests {
namespace {
void stale_and_malformed_requests() {
    Sheet s(16, 16, (std::uint64_t{1} << 60) + 23);
    const auto original = s.ctx.target;
    const auto token = s.state().token;
    const auto square = box(2, 2, 8, 8);
    lasso::Contour contour{square};
    const auto call = [&](Request r) { return s.edit->execute(s.ctx, s.tools, r).result; };
    CHECK(call({token, Origin::Assistant, "selection.unknown"}).verdict == Verdict::Invalid);
    CHECK(call({token, Origin::Assistant, operation(Action::Lasso), 2}).verdict == Verdict::Invalid);
    CHECK(call({token, Origin::Assistant, operation(Action::Lasso), 1, Stage{{&contour, 1}}}).verdict == Verdict::Invalid);
    CHECK(call({token, Origin::Assistant, operation(Action::Review), 1}).verdict == Verdict::Invalid);
    CHECK(call({token, Origin::Assistant, operation(Action::Stage), 1, lasso::Review{s.page()}}).verdict ==
          Verdict::Invalid);
    CHECK(call({token, static_cast<Origin>(-1), operation(Action::Lasso)}).verdict == Verdict::Invalid);
    CHECK(!s.tools.lasso && s.state().token == token);
    CHECK(s.stage(square).result.verdict == Verdict::Invalid);
    CHECK(!s.send(E::Activate, static_cast<Action>(777)).consumed);

    for (auto bad : {Target{original.document ^ (std::uint64_t{1} << 59), 0, original.layer},
                     Target{original.document, 1, original.layer},
                     Target{original.document, 0, original.layer + (std::uint64_t{1} << 40)}}) {
        const auto name = operation(Action::Lasso);
        CHECK(call({{bad, token.sequence}, Origin::Assistant, name}).verdict == Verdict::Stale);
        const auto id = static_cast<surface::Id>(Action::Lasso);
        CHECK(s.panel->route(s.ctx, s.tools, {{E::Activate}, id, Origin::Human, bad}).verdict == Verdict::Stale);
        CHECK(!s.tools.lasso);
    }
    const auto id = static_cast<surface::Id>(Action::Lasso);
    CHECK(s.panel->route(s.ctx, s.tools, {{E::Activate}, id, Origin::Assistant}).verdict == Verdict::Invalid);
    CHECK(s.panel->route(s.ctx, s.tools, {{E::Activate}, id}).changed);
    CHECK(s.stage(square, Origin::Assistant).result.changed);
    const Request apply{s.state().token, Origin::Assistant, operation(Action::Apply)};
    s.render();
    for (const auto& c : s.view.controls) CHECK(!c.hit.enabled);
    CHECK(s.send(E::Down, Action::Apply, center(s.bounds(Action::Apply))).verdict == Verdict::Busy);
    CHECK(s.send(E::Activate, Action::Apply).verdict == Verdict::Busy);
    CHECK(s.send(E::Escape, Action{}).verdict == Verdict::Busy);
    CHECK(!s.state().captured && s.state().token == apply.expected);
    CHECK(s.send(E::Activate, Action::Page, {}, 9, Origin::Assistant).verdict == Verdict::Ready);
    for (auto a : {Action::Apply, Action::Cancel, Action::Add, Action::Draw})
        CHECK(s.run(a, {}, Origin::Automation).result.verdict == Verdict::Busy);
    CHECK(s.run(Action::Review, lasso::Review{s.page()}).result.verdict == Verdict::Busy);
    CHECK(s.stage(square, Origin::Assistant).result.verdict == Verdict::Busy);
    CHECK(s.run(Action::Cancel, {}, Origin::Assistant).result.changed);
    s.render();
    CHECK(s.control(Action::Lasso).hit.enabled && !s.control(Action::Apply).hit.enabled);
    CHECK(s.stage(box(1, 1, 4, 6), Origin::Assistant).result.changed);
    CHECK(call(apply).verdict == Verdict::Stale && !s.state().undo && s.state().selected == 15);
    CHECK(s.run(Action::Apply, {}, Origin::Assistant).result.changed);
    CHECK(s.state().undo == 1 && s.state().committed == 15 && !s.state().owner);
    CHECK(s.run(Action::Apply).result.verdict == Verdict::Invalid);
    CHECK(s.session.document().target() == original && s.session.document().undo_depth() == 0);

    // No stale event may execute against another session, even with equal dimensions.
    Sheet other(16, 16, original.document + 1);
    Context mixed{s.session, other.workspace, s.ctx.target};
    const Request clear{s.state().token, Origin::Human, operation(Action::Clear)};
    CHECK(s.edit->execute(mixed, s.tools, clear).result.verdict == Verdict::Stale);
    CHECK(s.state().committed == 15);
    CHECK(s.edit->execute(other.ctx, other.tools, clear).result.verdict == Verdict::Stale);
    CHECK(s.state().committed == 15);
}

void protection() {
    Sheet s;
    s.click(Action::Lasso);
    s.trace_in_dock(box(2, 1, 12, 8));
    const auto before = s.state().token;
    const auto apply = center(s.bounds(Action::Apply));
    CHECK(s.send(E::Down, Action::Apply, apply).consumed);
    s.ctx.busy = true;
    CHECK(s.send(E::Up, Action::Apply, apply).verdict == Verdict::Busy);
    CHECK(!s.state().captured && s.state().token == before);
    s.render();
    for (const auto& c : s.view.controls) CHECK(!c.hit.enabled);
    CHECK(s.run(Action::Apply).result.verdict == Verdict::Busy);
    s.ctx.busy = false;
    s.render();
    const auto& doc = s.session.document();
    const auto original = doc.target();
    const auto line = s.session.mapped_ink({Event::Begin, 2, {3, 3, 43210, true}}, {1, 1});
    CHECK(line.verdict == Verdict::Ready && doc.drawing());
    CHECK(s.run(Action::Apply).result.verdict == Verdict::Busy);
    CHECK(s.run(Action::Review, lasso::Review{s.page()}).result.verdict == Verdict::Busy);
    CHECK(s.send(E::Activate, Action::Apply).verdict == Verdict::Busy);
    CHECK(doc.drawing() && s.state().token == before && s.state().selected == 70);
    CHECK(s.session.mapped_ink({Event::Cancel, 2, {}}, {}).verdict == Verdict::Ready);
    CHECK(!doc.drawing() && doc.target() == original);
    s.click(Action::Apply);
    CHECK(s.state().committed == 70 && !doc.undo_depth());

    const auto screen = center(s.workspace.layout().visible);
    s.workspace.pointer({input::Source::Pen, 11, input::Action::Down, screen.x, screen.y, true, true, 0, true});
    CHECK(s.workspace.inking());
    CHECK(s.run(Action::Clear).result.verdict == Verdict::Busy);
    CHECK(s.mouse(input::Action::Down, screen).verdict == Verdict::Busy && !s.state().captured);
    s.workspace.capture_lost();
    s.workspace.idle();
    CHECK(!s.workspace.captured() && doc.target() == original);
    CHECK(s.mouse(input::Action::Down, screen).changed);
    s.ctx.busy = true;
    CHECK(s.mouse(input::Action::Up, screen).verdict == Verdict::Busy && !s.state().captured);
    s.ctx.busy = false;
    CHECK(s.state().committed == 70);

    CHECK(s.run(Action::Clear).result.changed);
    s.render();
    const auto old = s.state().token;
    CHECK(s.session.create_layer(original) == Verdict::Ready);
    CHECK(s.send(E::Activate, Action::Apply).verdict == Verdict::Stale);
    CHECK(s.run(Action::Apply).result.verdict == Verdict::Stale);
    s.sync();
    CHECK(!s.state().owner && !s.state().undo && s.state().selected == 0);
    CHECK(s.edit->execute(s.ctx, s.tools, {old, Origin::Human, operation(Action::Apply)}).result.verdict ==
          Verdict::Stale);

    CHECK(s.session.select_layer(s.ctx.target, original.layer) == Verdict::Ready);
    s.sync();
    s.trace_in_dock(box(1, 1, 4, 5));
    CHECK(s.session.set_locked(s.ctx.target, true) == Verdict::Ready);
    CHECK(s.send(E::Activate, Action::Apply).verdict == Verdict::Stale);
    s.sync();
    CHECK(s.stage(box(1, 1, 4, 5)).result.verdict == Verdict::Invalid);
    for (const auto& c : s.view.controls) CHECK(!c.hit.enabled);
    CHECK(s.session.set_locked(s.ctx.target, false) == Verdict::Ready);
    s.sync();
    CHECK(s.session.set_visible(s.ctx.target, false) == Verdict::Ready);
    s.sync();
    CHECK(s.run(Action::Lasso).result.verdict == Verdict::Invalid);
    CHECK(s.session.set_visible(s.ctx.target, true) == Verdict::Ready);
    s.sync();
    CHECK(s.session.set_opacity(s.ctx.target, 0) == Verdict::Ready);
    s.sync();
    CHECK(s.stage(box(1, 2, 5, 6)).result.verdict == Verdict::Invalid);
    CHECK(s.session.set_opacity(s.ctx.target, 65535) == Verdict::Ready);
    s.sync();
    CHECK(s.mouse(input::Action::Down, screen).changed);
    CHECK(s.session.set_opacity(s.ctx.target, 49152) == Verdict::Ready);
    s.ctx.target = doc.target();
    CHECK(s.mouse(input::Action::Up, screen).verdict == Verdict::Stale);
    CHECK(!s.state().captured && s.edit->trace().empty() && !doc.drawing());
    s.sync();
    CHECK(!s.state().owner && !s.state().selected);
}
} // namespace

void target_guards() {
    stale_and_malformed_requests();
    protection();
    std::cout << "target, origin, stale command and busy checks passed\n";
}
} // namespace slopigment::studio::dockui::selection::tests
