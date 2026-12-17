// SPDX-License-Identifier: Apache-2.0
#include "modules/exposure/module.hpp"
#include "test_support.hpp"
#include "tools/assistant/json.hpp"
#include <limits>
#include <set>
#include <utility>

namespace {
using namespace slopigment::studio::exposure;
using slopigment::studio::Origin;
using slopigment::studio::Target;
using assistant::Json;

Frame number(const Json& value) {
    CHECK(value.integer() && value.u64() <= std::numeric_limits<Frame>::max());
    return static_cast<Frame>(value.u64());
}

std::vector<Frame> frames(const Json& values) {
    std::vector<Frame> result;
    for (const auto& f : values.list()) result.push_back(number(f));
    return result;
}

ShotRange range(const Json& args) {
    const auto& r = args.at("range");
    const auto& rate = r.at("rate");
    return {number(r.at("first")), number(r.at("last")),
            {number(rate.at("numerator")), number(rate.at("denominator"))}};
}

Point point(const Json& p) {
    return {p.at("x").as_int(), p.at("y").as_int()};
}

// Reader for these fixtures only. No external transport or live host is involved.
Command example_command(std::string_view id, const Json& a) {
    const auto frame = [&](std::string_view field) { return number(a.at(field)); };
    if (id == "exposure.create")
        return Create{range(a), a.at("first").u64(), a.at("last").u64()};
    if (id == "exposure.cell.set") {
        const auto& kind = a.at("kind").str();
        CHECK(kind == "Inbetween" || kind == "Blank");
        return SetCell{frame("frame"), kind == "Inbetween" ? Kind::Inbetween : Kind::Blank,
                       a.at("drawing").u64()};
    }
    if (id == "exposure.hold")
        return Hold{frame("anchor"), frame("first"), frame("count")};
    if (id == "exposure.retime") {
        const auto& style = a.at("notation").str();
        CHECK(style == "Counts" || style == "Starts");
        return Retime{frame("first"), frame("last"),
                      style == "Counts" ? Notation::Counts : Notation::Starts,
                      frames(a.at("values"))};
    }
    if (id == "exposure.conform") return Conform{range(a)};
    if (id == "exposure.cue.set") {
        const auto& cue = a.at("cue");
        const auto width = cue.at("width_q8").u64();
        CHECK(width <= 65535);
        return SetWidthCue{frame("frame"), WidthCue{point(cue.at("position")),
                                                   static_cast<std::uint16_t>(width)}};
    }
    if (id == "exposure.undo") return Undo{};
    if (id == "exposure.redo") return Redo{};
    if (id == "exposure.inspect") return Inspect{};
    if (id == "exposure.timing") return Timing{};
    if (id == "exposure.gaps") return Gaps{frame("left"), frame("right")};
    if (id == "exposure.references") {
        const auto& p = a.at("align");
        return References{frame("frame"), Registration{point(p.at("left")), point(p.at("right")),
                                                        point(p.at("destination"))}};
    }
    if (id == "exposure.sample") {
        CHECK(a.at("clock").str() == "Shot");
        return Sample{a.at("elapsed_us").u64(), Clock::Shot};
    }
    CHECK(id == "exposure.sprite_plan" && a.at("clock").str() == "Sequence");
    PlanSprite plan{{}, Clock::Sequence};
    for (const auto& v : a.at("frames").list()) plan.frames.push_back(v.u64());
    return plan;
}

void verify_value(const Value& value, const Json& expect) {
    if (const auto* state = std::get_if<State>(&value)) {
        CHECK(state->range.first == expect.at("first").u64());
        const auto& drawings = expect.at("drawings").list();
        CHECK(state->rows.size() == drawings.size());
        for (std::size_t i = 0; i < drawings.size(); ++i)
            CHECK(state->rows[i].drawing == drawings[i].u64());
    } else if (const auto* runs = std::get_if<std::vector<Run>>(&value)) {
        std::vector<Frame> firsts, counts;
        for (const auto& run : *runs) {
            firsts.push_back(run.first);
            counts.push_back(run.count);
        }
        CHECK(firsts == frames(expect.at("firsts")));
        CHECK(counts == frames(expect.at("counts")));
    } else if (const auto* gaps = std::get_if<std::vector<Frame>>(&value)) {
        CHECK(*gaps == frames(expect.at("frames")));
    } else if (const auto* guides = std::get_if<Guides>(&value)) {
        CHECK(guides->left.dx_px == expect.at("left_dx_px").i64());
        CHECK(guides->right.dy_px == expect.at("right_dy_px").i64());
        CHECK(guides->cue && guides->cue->width_q8 == expect.at("width_q8").u64());
    } else if (const auto* sample = std::get_if<View>(&value)) {
        CHECK(sample->local == expect.at("local").u64());
        CHECK(sample->slot.drawing == expect.at("drawing").u64());
    } else if (const auto* plan = std::get_if<SpritePlan>(&value)) {
        CHECK(plan->start_ms == expect.at("start_ms").u64());
        std::int64_t total = 0;
        for (const auto& time : plan->times) total += time.duration_ms;
        CHECK(total == expect.at("total_ms").i64());
        CHECK(plan->holds.size() == expect.at("holds").u64());
    }
}

State replay(const Json& catalog, Origin origin) {
    const auto& example = catalog.at("example");
    const auto& expected = example.at("expected");
    const Target live{expected.at("document").u64(), expected.at("revision").u64(),
                      expected.at("layer").u64()};
    const auto shot = example.at("shot").u64();
    Sheet sheet(live.document, live.layer, shot);
    std::set<std::string_view> executed;
    for (const auto& step : example.at("steps").list()) {
        const auto& id = step.at("operation").str();
        const auto& spec = catalog.at("operations").at(id);
        CHECK(!spec.at("purpose_ja").str().empty());
        CHECK(catalog.at("history").has(spec.at("history").str()));
        for (const auto& error : spec.at("errors").list())
            CHECK(catalog.at("errors").has(error.str()));
        const bool read = spec.at("access").str() == "Read";
        CHECK(read || spec.at("access").str() == "Edit");
        CHECK(read == (spec.at("history").str() == "none"));
        const auto& args = step.at("args");
        for (const auto& [key, _] : args.obj()) CHECK(spec.at("args").has(key));
        for (const auto& [key, _] : spec.at("args").obj())
            CHECK(args.has(key) || (spec.has("defaults") && spec.at("defaults").has(key)));
        const Request request{live, shot, step.at("revision").u64(), example_command(id, args),
                              number(catalog.at("version"))};
        CHECK(id == operation_id(request.command));
        const auto before = sheet.revision();
        const auto reply = sheet.invoke({live, origin, read ? Access::Read : Access::Edit}, request);
        const auto& expect = step.at("expect");
        CHECK(error_id(reply.error) == expect.get_str("error", "ok"));
        CHECK(reply.revision == expect.at("revision").u64());
        CHECK(reply.changed == expect.get_bool("changed", reply.revision != before));
        if (expect.has("undo")) CHECK(reply.undo == expect.at("undo").u64());
        if (expect.has("redo")) CHECK(reply.redo == expect.at("redo").u64());
        if (reply.error == Error::Ok) {
            CHECK(read != std::holds_alternative<std::monostate>(reply.value));
            verify_value(reply.value, expect);
            executed.insert(id);
        }
    }
    CHECK(executed.size() == std::variant_size_v<Command>);
    CHECK(executed.size() == catalog.at("operations").obj().size());
    return std::get<State>(sheet.invoke({live, origin, Access::Read},
                                      {live, shot, sheet.revision(), Inspect{}}).value);
}
} // namespace

void test_operation_examples() {
    try {
        const auto catalog = assistant::parse(operations_json());
        CHECK(catalog.at("units").at("range").at("max_frames").u64() == Sheet::max_rows);
        CHECK(catalog.at("history").at("max_steps").u64() == Sheet::max_history);
        for (int i = 0; i <= static_cast<int>(Error::Limit); ++i)
            CHECK(!catalog.at("errors").at(error_id(static_cast<Error>(i))).str().empty());
        const auto human = replay(catalog, Origin::Human);
        CHECK(human == replay(catalog, Origin::Assistant));
        CHECK(human == replay(catalog, Origin::Automation));
    } catch (const assistant::Failure& e) {
        throw std::runtime_error(e.code + " " + e.message + " " + e.path);
    }
}
