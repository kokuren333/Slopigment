// SPDX-License-Identifier: Apache-2.0
#include "modules/lasso/module.hpp"
#include "test_support.hpp"
#include "tools/assistant/json.hpp"
#include <algorithm>
#include <array>

namespace slopigment::studio::lasso {
namespace {
using assistant::Json;

Bounds bounds(const Json& value) {
    const auto& a = value.list();
    CHECK(a.size() == 4);
    return {a[0].as_int(), a[1].as_int(), a[2].as_int(), a[3].as_int()};
}
Mode mode(std::string_view name) {
    if (name == "replace") return Mode::Replace;
    if (name == "add") return Mode::Add;
    if (name == "subtract") return Mode::Subtract;
    CHECK(name == "intersect");
    return Mode::Intersect;
}
std::string_view status_name(Status status) {
    for (const auto& info : transform::statuses())
        if (status == info.status) return info.id;
    throw std::runtime_error("unknown transform status");
}

void replay(const Json& example, std::uint32_t version, Origin origin) {
    const auto& init = example.at("initial");
    const auto& target = init.at("target");
    const Target start{target.at("document").u64(), target.at("revision").u64(),
                       target.at("layer").u64()};
    const Bounds source = bounds(init.at("source"));
    LayerModel model(source.right, source.bottom);
    CHECK(model.selected_id() == start.layer && init.at("placement").str() == "identity");
    transform::Selection selection(model, start, {source, {}}, init.at("gray").as_int());
    transform::Token token{start, init.at("sequence").u64()};
    for (const auto& step : example.at("commands").list()) {
        CHECK(token == selection.state().token);
        const auto& id = step.at("id").str();
        const auto& args = step.at("args");
        const auto run = [&](const Command& cmd) {
            auto result = execute_named(selection, token, origin, id, version, cmd, {token.target});
            if (result.state) token = result.state->token;
            CHECK(status_name(result.status) == step.at("status").str());
            return result;
        };
        if (id == "lasso.stage") {
            std::vector<std::vector<Point>> storage;
            for (const auto& loop : args.at("contours").list()) {
                auto& points = storage.emplace_back();
                for (const auto& p : loop.list()) {
                    CHECK(p.list().size() == 2);
                    points.push_back({p.list()[0].as_int(), p.list()[1].as_int()});
                }
            }
            std::vector<Contour> contours;
            for (const auto& loop : storage) contours.emplace_back(loop);
            Stage stage{contours};
            if (args.has("mode")) stage.mode = mode(args.at("mode").str());
            run(stage);
        } else if (id == "lasso.review") {
            Review request{bounds(args.at("region"))};
            request.opacity = args.get_int("opacity", request.opacity);
            request.tolerance = args.get_int("tolerance", request.tolerance);
            std::vector<std::uint16_t> samples;
            if (const auto* ref = args.find("reference")) {
                for (const auto& v : ref->at("mask").list()) {
                    CHECK(v.u64() <= 65535);
                    samples.push_back(static_cast<std::uint16_t>(v.u64()));
                }
                request.reference = Reference{bounds(ref->at("source")), samples};
            }
            const auto result = run(request);
            CHECK(result.comparison.has_value() == step.has("comparison"));
            if (result.comparison) {
                const auto& c = *result.comparison;
                const std::array values{c.extra, c.missing, c.edges, c.reference_edges,
                                        c.matched, c.reference_matched};
                const auto& expected = step.at("comparison").list();
                CHECK(values.size() == expected.size());
                for (std::size_t i = 0; i < values.size(); ++i) CHECK(values[i] == expected[i].u64());
            }
        } else {
            CHECK(args.obj().empty());
            transform::Command cmd;
            if (id == "transform.commit") cmd = transform::Commit{};
            else if (id == "transform.cancel") cmd = transform::Cancel{};
            else if (id == "transform.undo") cmd = transform::Undo{};
            else if (id == "transform.redo") cmd = transform::Redo{};
            else throw std::runtime_error("unknown example command");
            const auto result = selection.execute_named(token, origin, id, version, cmd, {token.target});
            CHECK(status_name(result.status) == step.at("status").str());
            token = result.state.value().token;
        }
        const auto mask = selection.execute(token, origin, transform::Preview{source, 1, true},
                                            {token.target});
        CHECK(mask.status == Status::Ok);
        CHECK(std::count_if(mask.pixels.begin(), mask.pixels.end(),
                            [](auto p) { return p.mask > 0; }) == step.at("positive").as_int());
    }
    const auto& end = example.at("final");
    CHECK(token.target.revision == end.at("revision").u64());
    CHECK(selection.state().undo_count == end.at("undo_count").u64());
    CHECK(selection.state().redo_count == end.at("redo_count").u64());
    CHECK(!selection.state().owner);
}
} // namespace

void replay_examples() {
    const auto catalog = assistant::parse(operations_json());
    const auto& ops = catalog.at("operations").list();
    CHECK(ops.size() == std::variant_size_v<Command>);
    const auto& limits = ops[0].at("arguments").at("contours");
    CHECK(limits.at("max").u64() == max_contours);
    CHECK(limits.at("max_abs_coordinate").as_int() == max_coordinate);
    CHECK(limits.at("max_points_total").u64() == max_points);
    CHECK(ops[0].at("raster").at("max_edge_rows").u64() == max_crossings);
    CHECK(ops[1].at("arguments").at("region").at("max_area").u64() == max_review_pixels);
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation})
        replay(catalog.at("example"), static_cast<std::uint32_t>(catalog.at("version").u64()), origin);
}
} // namespace slopigment::studio::lasso
