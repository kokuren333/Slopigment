// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "tools/assistant/json.hpp"
#include <iostream>
#include <limits>

namespace manga_checks {
namespace {
p::Command example_command(const assistant::Json& step) {
    const auto& args = step.at("args").list();
    const auto& op = step.at("id").str();
    if (op == "panels.split" || op == "panels.adjust") {
        const auto& cut = args.at(1).list();
        const auto point = [](const assistant::Json& pair) {
            return p::Point{double(pair.list().at(0).as_int()), double(pair.list().at(1).as_int())};
        };
        const p::Cut line{point(cut.at(0)), point(cut.at(1)), double(cut.at(2).as_int())};
        if (op == "panels.split") return p::Split{args.at(0).u64(), line};
        return p::Adjust{args.at(0).u64(), line};
    }
    if (op == "panels.inspect") return p::Inspect{args.at(0).flag()};
    CHECK(args.empty());
    if (op == "panels.commit") return p::Commit{};
    if (op == "panels.undo") return p::Undo{};
    if (op == "panels.redo") return p::Redo{};
    throw std::runtime_error("unexpected example command " + op);
}

void examples_and_parity() {
    const auto guide = assistant::parse(m::operation_guide());
    const auto& example = guide.at("example");
    const auto& size = example.at("size_px").list();
    Fixture code(size.at(0).as_int(), size.at(1).as_int());
    const auto& target = example.at("target").list();
    auto token = code.state().token;
    CHECK(token.target == Target{target.at(0).u64(), target.at(1).u64(), target.at(2).u64()});
    CHECK(token.sequence == example.at("sequence").u64());
    for (const auto& step : example.at("steps").list()) {
        const auto reply = code.panel.execute_named(code.context, token, Origin::Automation,
            step.at("id").str(), static_cast<std::uint32_t>(guide.at("version").u64()), example_command(step));
        CHECK(reply.status == Status::Ok && reply.layout);
        if (step.at("id").str() == "panels.inspect") {
            CHECK(reply.layout == code.state().draft);
            CHECK(reply.layout->divisions.front().cut.gutter_mm == 2);
            CHECK(code.state().candidate->divisions.front().cut.gutter_mm == 6);
        }
        token = reply.token;
    }
    const auto& end = example.at("end");
    const auto expected = code.state();
    CHECK(token.sequence == end.at("sequence").u64());
    CHECK(expected.draft_revision == end.at("draft_revision").u64());
    CHECK(expected.undo_depth == end.at("undo_depth").u64());
    CHECK(expected.draft->divisions.front().cut.gutter_mm == end.at("gutter_mm").as_int());
    const auto& panel_ids = end.at("panel_ids").list();
    CHECK(ids(*expected.draft) == std::vector<p::PanelId>{panel_ids[0].u64(), panel_ids[1].u64()});
    code.no_ink();

    for (const auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        Fixture f;
        for (const auto& action : guide.at("activation_example").list()) {
            if (origin == Origin::Human) f.tap(action.str());
            else f.key(action.str(), origin);
        }
        const auto actual = f.state();
        CHECK(*expected.draft == *actual.draft && !actual.candidate);
        CHECK(actual.token == expected.token && actual.undo_depth == expected.undo_depth);
        CHECK(actual.redo_depth == expected.redo_depth && actual.draft_revision == expected.draft_revision);
        f.no_ink();

        // The full engine catalog also works through the panel's typed gate.
        Fixture engine(200, 300);
        auto entries = p::operations();
        for (std::size_t i = 1; i <= entries.size(); ++i) {
            const auto it = std::find_if(entries.begin(), entries.end(),
                                         [i](const auto& op) { return op.example_step == i; });
            CHECK(it != entries.end());
            const auto r = engine.panel.execute_named(engine.context, engine.state().token, origin,
                                                       it->id, it->version, it->example());
            CHECK(r.status == Status::Ok && r.layout);
        }
        CHECK(engine.state().token.sequence == 10 && engine.state().draft_revision == 3);
        CHECK(engine.state().undo_depth == 1 && !engine.state().candidate);
        engine.no_ink();
    }
}

void rejected_edits() {
    Fixture f;
    const auto original = f.state();
    const auto reject = [&](const p::Command& cmd, Status why) {
        const auto r = f.run(cmd);
        CHECK(r.status == why && !r.layout && r.token == original.token);
        const auto now = f.state();
        CHECK(now.draft == original.draft && !now.candidate && !now.undo_depth);
    };
    reject(p::Split{1, {{10,20},{10,20},1}}, Status::InvalidCut);
    reject(p::Split{1, {{0,0},{std::numeric_limits<double>::infinity(),2},1}}, Status::InvalidCut);
    reject(p::Split{1, {{0,0},{0,900},1}}, Status::TooSmall);
    reject(p::Split{1, {{0,8},{9,0},0}}, Status::TooSmall);
    reject(p::Split{1, {{1,1},{8,8},-0.1}}, Status::InvalidGutter);
    reject(p::Split{1, {{0,450},{600,450},90}}, Status::TooSmall);
    reject(p::Split{42, {{0,450},{600,450},1}}, Status::UnknownPanel);
    reject(p::SetPage{{0,{},0}}, Status::InvalidPage);
    reject(p::Undo{}, Status::NoHistory);
    reject(p::Commit{}, Status::NoPreview);
    CHECK(f.panel.execute_named(f.context, original.token, Origin::Human,
                                "panels.undo", 1, p::Redo{}).status == Status::Unsupported);
    CHECK(f.panel.execute_named(f.context, original.token, Origin::Human,
                                "panels.undo", 2, p::Undo{}).status == Status::Unsupported);
    const auto proposal = f.ok(p::Split{1, {{0,450},{600,450},2}}, Origin::Assistant);
    CHECK(f.panel.execute_named(f.context, original.token, Origin::Assistant,
                                "panels.commit", 1, p::Commit{}).status == Status::Stale);
    CHECK(f.run(p::Cancel{}).status == Status::Busy);
    CHECK(f.run(p::Adjust{1, {{1,1},{1,1},2}}, Origin::Assistant).status == Status::InvalidCut);
    CHECK(f.state().candidate == proposal.layout && f.state().draft == original.draft);
    f.key("manga.cancel");
    CHECK(!f.state().candidate && !f.state().undo_depth);
    f.no_ink();

    Fixture tiny(1, 1);
    CHECK(tiny.state().next_gutter_mm == 0);
    auto r = tiny.event(E::Activate, tiny.action("manga.split.rows").id);
    CHECK(r.consumed && !r.changed && r.verdict == Verdict::Invalid && !r.message.empty());
    CHECK(!tiny.state().candidate && tiny.state().draft->panels.size() == 1);
}

void capture_and_rollback() {
    Fixture f;
    f.key("manga.split.columns");
    f.key("manga.commit");
    f.key("manga.undo");
    const auto original = f.state();
    const auto a = f.action("manga.page");
    const auto begin = at(a.bounds, 0.05, 0.5), end = at(a.bounds, 0.96, 0.5);
    CHECK(!f.event(E::Move, a.id, begin).consumed && !f.event(E::Up, a.id, end).consumed);
    CHECK(!f.event(E::Down, 0, begin).consumed);
    CHECK(f.event(E::Down, a.id, {0, 0}).verdict == Verdict::Invalid);
    CHECK(f.event(E::Activate, 999999).verdict == Verdict::Invalid);
    CHECK(f.event(E::Activate, a.id, {}, 0, static_cast<Origin>(99)).verdict == Verdict::Invalid);
    CHECK(f.state().token == original.token);

    const auto hidden = f.action("manga.split.rows");
    f.key("manga.mode.preview");
    CHECK(f.event(E::Activate, hidden.id).verdict == Verdict::Invalid);
    CHECK(f.state().token == original.token);
    f.key("manga.mode.edit");
    (void)f.view();

    const auto start = [&]() {
        CHECK(f.event(E::Down, a.id, begin).consumed);
        CHECK(f.event(E::Move, a.id, end).changed);
        CHECK(f.state().captured && f.state().candidate && !f.state().undo_depth);
        CHECK(f.action("manga.page").bounds == a.bounds);
    };
    const auto restored = [&]() {
        const auto s = f.state();
        CHECK(!s.captured && !s.candidate && s.draft == original.draft);
        CHECK(s.undo_depth == 0 && s.redo_depth == 1);
        CHECK(!f.event(E::Up, a.id, end).changed);
        (void)f.view();
    };
    start();
    const auto valid = f.state().candidate;
    CHECK(f.event(E::Move, a.id, begin, 98).verdict == Verdict::Busy);
    CHECK(f.event(E::Up, a.id, end, 7, Origin::Assistant).verdict == Verdict::Busy);
    CHECK(f.event(E::Down, a.id, end, 9).verdict == Verdict::Busy);
    CHECK(f.event(E::Cancel, 0, {}, 9).verdict == Verdict::Busy);
    CHECK(f.run(p::Commit{}, Origin::Human).status == Status::Busy);
    CHECK(f.state().candidate == valid);
    CHECK(f.event(E::Cancel, 0).consumed);
    restored();
    start();
    CHECK(f.event(E::Up, a.id, begin).verdict == Verdict::Invalid);
    restored();
    start();
    CHECK(f.event(E::Up, 0, {-1000, 400}).verdict == Verdict::Invalid);
    restored();
    start();
    CHECK(f.event(E::Escape, 0, {}, 0).consumed);
    restored();
    start();
    f.bounds.x++;
    (void)f.view();
    f.bounds.x--;
    restored();
    start();
    f.context.busy = true;
    CHECK(f.event(E::Up, a.id, end).verdict == Verdict::Busy);
    f.context.busy = false;
    restored();
    start();
    auto stale = f.context.target;
    ++stale.revision;
    CHECK(f.event(E::Up, a.id, end, 7, Origin::Human, stale).verdict == Verdict::Stale);
    restored();

    const auto near_edge = at(a.bounds, 0.1, 0.001);
    CHECK(f.event(E::Down, a.id, near_edge).consumed);
    CHECK(f.event(E::Move, a.id, end).changed);
    const auto up = f.event(E::Up, a.id, at(a.bounds, 0.95, 0.001));
    CHECK(up.verdict == Verdict::Invalid && !up.message.empty());
    restored();
    f.key("manga.redo");
    CHECK(f.state().draft->divisions.size() == 1);
    f.no_ink();
}

void nested_gestures() {
    Fixture f;
    f.key("manga.split.rows");
    const auto first = f.state();
    const auto a = f.action("manga.page");
    const auto centre = at(a.bounds);
    const auto below = at(a.bounds, 0.5, 0.62);
    const auto start = at(a.bounds, 0.28, 0.04);
    const auto end = at(a.bounds, 0.38, 0.46);
    const auto preserved = [&]() {
        const auto s = f.state();
        CHECK(s.candidate && *s.candidate == *first.candidate && !s.captured);
        CHECK(s.owner == first.owner && s.selected == first.selected);
        CHECK(!s.undo_depth && s.draft == first.draft);
        (void)f.view();
    };
    CHECK(f.event(E::Down, a.id, centre).consumed);
    CHECK(f.event(E::Move, a.id, below).changed);
    CHECK(f.state().candidate->divisions.front().cut.a.y > 450);
    CHECK(f.event(E::Cancel, 0, {}, 0).consumed);
    preserved();

    CHECK(f.event(E::Down, a.id, start).consumed);
    CHECK(f.event(E::Move, a.id, end).changed);
    CHECK(f.state().candidate->panels.size() == 3);
    CHECK(f.event(E::Move, a.id, start).verdict == Verdict::Invalid);
    CHECK(*f.state().displayed == *first.candidate && f.state().selected == first.selected);
    CHECK(f.run(p::Commit{}, Origin::Human).status == Status::Busy);
    CHECK(f.event(E::Move, a.id, end).verdict == Verdict::Ready);
    CHECK(f.state().displayed == f.state().candidate);
    CHECK(f.event(E::Up, a.id, start).verdict == Verdict::Invalid);
    preserved();

    f.drag("manga.page", start, end);
    const auto combined = f.state().candidate;
    CHECK(combined->panels.size() == 3 && combined->divisions.size() == 2);
    CHECK(f.event(E::Down, a.id, centre).consumed);
    CHECK(f.event(E::Move, a.id, below).changed);
    CHECK(f.event(E::Up, a.id, at(a.bounds, 0.5, 0.001)).verdict == Verdict::Invalid);
    CHECK(*f.state().candidate == *combined);
    f.key("manga.commit");
    CHECK(f.state().undo_depth == 1 && *f.state().draft == *combined);
    f.key("manga.undo");
    CHECK(f.state().draft == first.draft);
    f.no_ink();
}

void live_document_guards() {
    Fixture f;
    const auto root = f.state();
    const auto split = f.action("manga.split.rows");
    const auto tip = at(f.workspace.layout().visible);
    f.workspace.pointer({input::Source::Pen, 19, input::Action::Down, tip.x, tip.y, true, true, 0});
    CHECK(f.workspace.inking() && !f.session.document().drawing());
    CHECK(f.event(E::Activate, split.id).verdict == Verdict::Busy);
    CHECK(f.panel.execute_named(f.context, root.token, Origin::Automation, "panels.split", 1,
                                p::Split{1, {{0,450}, {600,450}, 2}}).status == Status::Busy);
    f.workspace.capture_lost(19);
    CHECK(f.state().token == root.token && !f.state().candidate);
    f.no_ink();

    f.key("manga.split.rows");
    f.key("manga.commit");
    const auto layer_one = f.state();
    f.key("manga.gutter.wide");
    const auto commit = f.action("manga.commit");
    const auto original = f.context.target;
    CHECK(f.session.create_layer(original) == Verdict::Ready);
    CHECK(f.event(E::Activate, commit.id).verdict == Verdict::Stale);
    CHECK(!f.panel.inspect(f.context));
    f.context.target = f.session.document().target();
    CHECK(f.event(E::Activate, commit.id, {}, 7, Origin::Human, original).verdict == Verdict::Stale);
    CHECK(f.state().draft->panels.size() == 1 && !f.state().candidate);
    f.key("manga.split.columns");
    f.key("manga.commit");
    CHECK(f.session.select_layer(f.context.target, original.layer) == Verdict::Ready);
    f.context.target = f.session.document().target();
    CHECK(f.state().draft == layer_one.draft && !f.state().candidate);
    CHECK(f.state().undo_depth == 1 && f.state().token.target == f.context.target);
    CHECK(f.panel.execute_named(f.context, layer_one.token, Origin::Human,
                                "panels.undo", 1, p::Undo{}).status == Status::Stale);

    const auto undo = f.action("manga.undo");
    const auto pos = at(undo.bounds);
    CHECK(f.event(E::Down, undo.id, pos).consumed);
    CHECK(!f.event(E::Up, undo.id, {0, 0}).changed);
    CHECK(f.state().draft == layer_one.draft && !f.state().captured);
    CHECK(f.session.mapped_ink({Event::Begin, 80, {10, 10, 65535, true}}, {}).verdict == Verdict::Ready);
    CHECK(f.event(E::Activate, undo.id).verdict == Verdict::Busy);
    CHECK(!f.panel.inspect(f.context));
    const auto blocked = f.view();
    CHECK(std::none_of(blocked.controls.begin(), blocked.controls.end(),
                       [](const auto& c) { return c.hit.enabled; }));
    CHECK(f.session.mapped_ink({Event::End, 80, {10, 10, 65535, true}}, {}).committed);
    CHECK(f.event(E::Activate, undo.id).verdict == Verdict::Stale);
    f.context.target = f.session.document().target();
    CHECK(f.state().draft == layer_one.draft && !f.state().candidate);
    const auto& doc = f.session.document();
    CHECK(doc.undo_depth() == 1 && doc.layers().canvas(original.layer).alpha(10, 10) == 65535);
    f.key("manga.undo");
    CHECK(f.state().draft->panels.size() == 1 && f.state().redo_depth == 1);
    CHECK(doc.target() == f.context.target && doc.undo_depth() == 1);
    CHECK(doc.layers().canvas(original.layer).alpha(10, 10) == 65535);

    for (int variant = 0; variant < 3; ++variant) {
        auto set = [&](bool blocked) {
            const auto t = doc.target();
            CHECK((variant == 0 ? f.session.set_locked(t, blocked) : variant == 1 ?
                f.session.set_visible(t, !blocked) : f.session.set_opacity(t, blocked ? 0 : 65535))
                == Verdict::Ready);
            f.context.target = doc.target();
        };
        set(true);
        CHECK(!f.panel.inspect(f.context));
        CHECK(f.panel.execute_named(f.context, {doc.target(), 0}, Origin::Automation,
                                    "panels.redo", 1, p::Redo{}).status == Status::Locked);
        CHECK(f.event(E::Activate, undo.id).verdict == Verdict::Invalid);
        (void)f.view();
        set(false);
        CHECK(f.state().redo_depth == 1);
    }
    f.key("manga.redo");
    CHECK(f.state().draft == layer_one.draft);
    Fixture other;
    ui::Context inconsistent{f.session, other.workspace, f.context.target};
    const auto page = f.action("manga.page");
    CHECK(f.event(E::Down, page.id, at(page.bounds,0.18,0.15)).consumed);
    CHECK(f.event(E::Move, page.id, at(page.bounds,0.86,0.31)).changed);
    CHECK(!f.panel.inspect(inconsistent));
    CHECK(!f.state().captured && !f.state().candidate && f.state().draft == layer_one.draft);
    CHECK(f.panel.execute_named(other.context, other.state().token, Origin::Automation,
                                "panels.undo", 1, p::Undo{}).status == Status::Stale);
    CHECK(!f.workspace.unsaved() && doc.undo_depth() == 1);
}

} // namespace
} // namespace manga_checks

int main() {
    using namespace manga_checks;
    try {
        examples_and_parity();
        rejected_edits();
        capture_and_rollback();
        nested_gestures();
        live_document_guards();
        surface_layout();
        diagonal_drag();
        spacing_comparison();
        dense_grid();
        page_margins();
        reading_check();
        vertical_sequence();
        spread_focus();
        std::cout << "dock_manga passed\n";
        return 0;
    } catch (const assistant::Failure& failure) {
        std::cerr << failure.code << " " << failure.message << "\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
    }
    return 1;
}
