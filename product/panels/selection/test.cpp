// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "tools/assistant/json.hpp"

namespace slopigment::studio::dockui::selection::tests {
namespace {
void compare(const Sheet& a, const Sheet& b) {
    const auto x = a.state(), y = b.state();
    CHECK(a.tools.lasso == b.tools.lasso && x.mode == y.mode && x.detail == y.detail);
    CHECK(x.token == y.token && x.captured == y.captured && x.owner.has_value() == y.owner.has_value());
    CHECK(x.selected == y.selected && x.committed == y.committed && same(x.bounds, y.bounds));
    CHECK(x.undo == y.undo && x.redo == y.redo);
    CHECK(a.session.document().undo_depth() == 0 && b.session.document().undo_depth() == 0);
    CHECK(a.session.document().target() == a.ctx.target && b.session.document().target() == b.ctx.target);
}

void replay(Origin origin, bool keyboard) {
    const auto catalog = assistant::parse(operations_json());
    const auto& sample = catalog.at("example");
    const auto& names = catalog.at("operations").list();
    const auto version = static_cast<std::uint32_t>(catalog.at("version").u64());
    CHECK(version == 1 && names.size() == static_cast<std::size_t>(Action::Review));
    std::set<std::string> declared, called;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& name = names[i].at("id").str();
        CHECK(name.starts_with("selection.") && operation(static_cast<Action>(i + 1)) == name);
        CHECK(declared.insert(name).second);
    }

    const int w = sample.at("width").as_int(), h = sample.at("height").as_int();
    const auto document = sample.at("document").u64();
    Sheet human(w, h, document), client(w, h, document);
    for (const auto& step : sample.at("commands").list()) {
        const auto& name = step.at("id").str();
        const auto found = std::ranges::find_if(names, [&](auto& r) { return r.at("id").str() == name; });
        CHECK(found != names.end());
        const auto a = static_cast<Action>(found - names.begin() + 1);
        called.insert(name);
        Request request{client.state().token, origin, name, version};
        std::vector<Point> points;
        lasso::Contour loop;
        if (a == Action::Stage) {
            const auto& loops = step.at("args").at("contours").list();
            CHECK(loops.size() == 1);
            for (const auto& p : loops[0].list())
                points.push_back({p.list().at(0).as_int(), p.list().at(1).as_int()});
            loop = points;
            request.arguments = Stage{{&loop, 1}};
            human.trace_in_dock(loop);
        } else if (a == Action::Review) {
            const auto& args = step.at("args");
            const auto& r = args.at("region").list();
            const lasso::Review review{{r.at(0).as_int(), r.at(1).as_int(), r.at(2).as_int(), r.at(3).as_int()},
                                       args.at("opacity").as_int()};
            request.arguments = review;
            CHECK(human.run(a, review).selected == step.at("window").u64());
        } else {
            human.click(a, keyboard);
        }
        const auto response = client.edit->execute(client.ctx, client.tools, request);
        CHECK(response.result.consumed && response.result.verdict == Verdict::Ready);
        CHECK(response.state.selected == step.at("selected").u64());
        if (a == Action::Review) CHECK(response.selected == step.at("window").u64());
        compare(human, client);
        CHECK(human.read() == client.read(origin));
    }
    const auto& end = sample.at("final");
    CHECK(called == declared);
    CHECK(client.state().undo == end.at("undo").u64() && client.state().redo == end.at("redo").u64());
    CHECK(client.state().selected == end.at("selected").u64() && !client.state().owner);
    CHECK(client.session.document().target().revision == end.at("document_revision").u64());
}
} // namespace
} // namespace slopigment::studio::dockui::selection::tests

int main() try {
    using namespace slopigment::studio;
    using namespace dockui::selection::tests;
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation})
        for (bool keyboard : {false, true}) replay(origin, keyboard);
    std::cout << "selection command replay and panel parity passed\n";
    geometry();
    canvas_events();
    target_guards();
    mask_checks();
    canvas_overlay();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
} catch (const assistant::Failure& error) {
    std::cerr << error.message << '\n';
    return 1;
}
