// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/test.hpp"

#include <iostream>
#include <limits>
#include <set>

namespace slopigment::studio::dockui::timeline::tests {

std::vector<std::optional<std::uint16_t>> readback(const Fixture& f) {
    std::vector<std::optional<std::uint16_t>> result;
    const auto count = f.state().sheet.rows.size();
    const auto& stack = f.session.document().layers();
    for (Frame frame = 1; frame <= count; ++frame)
        for (int y = 0; y < stack.height(); ++y)
            for (int x = 0; x < stack.width(); ++x)
                result.push_back(f.panel.alpha(f.context, frame, x, y));
    return result;
}

void keyed_interval() {
    Fixture f;
    f.ink(3, 4);
    f.apply(Create{});
    const auto initial = f.state();
    CHECK(initial.sheet.range == ex::ShotRange{1, 24, {24, 1}});
    CHECK(initial.sheet.rows.front().kind == Kind::Key && initial.sheet.rows.back().kind == Kind::Key);
    CHECK(initial.sheet.rows.front().drawing == initial.sheet.rows.back().drawing);
    CHECK(initial.sheet.rows.front().source != initial.sheet.rows.back().source);
    CHECK(!initial.sheet.still && initial.pending.size() == 22);
    CHECK(initial.selected == 1 && initial.radius == 1);
    // Register poses out of playback order, then fill only the open interval.
    for (Frame key : {16u, 3u, 10u}) {
        f.ink(static_cast<int>(key), 9);
        f.apply(Key{key});
    }
    f.apply(Select{3});
    CHECK(f.state().left == 3 && f.state().right == 10);
    CHECK(f.state().pending == std::vector<Frame>{4, 5, 6, 7, 8, 9});
    f.apply(ex::Hold{3, 3, 2});
    f.apply(Inbetween{8});
    f.apply(Protect{8});
    f.apply(Blank{6});
    f.apply(Inbetween{7});
    f.apply(Reuse{17, 7});
    CHECK(f.state().pending == std::vector<Frame>{5, 9});
    CHECK(f.panel.alpha(f.context, 6, 3, 4) == 0);
    CHECK(!f.panel.alpha(f.context, 9, 3, 4));
    f.ink(24, 24, 32768);
    const auto original = f.session.document().target();
    const auto depth = f.session.document().undo_depth();
    const auto before = f.state();
    const auto first_pixels = readback(f);
    const auto old_request = f.request(Inbetween{7});
    f.apply(ex::Hold{3, 3, 3});
    auto extended = f.state();
    const auto held_pixels = readback(f);
    CHECK(first_pixels != held_pixels);
    CHECK(extended.pending == std::vector<Frame>{9});
    CHECK(extended.sheet.rows[4] == ex::Slot{Kind::Hold, before.sheet.rows[2].drawing, 3});
    for (Frame i = 0; i < 24; ++i)
        if (i != 4) CHECK(extended.sheet.rows[i] == before.sheet.rows[i]);
    CHECK(f.panel.alpha(f.context, 5, 3, 9) == 65535);
    CHECK(f.panel.alpha(f.context, 5, 10, 9) == 0);
    f.reject(ex::Hold{3, 3, 4});
    for (Frame protected_frame : {1u, 3u, 4u, 5u, 6u, 8u, 10u, 24u})
        f.reject(Inbetween{protected_frame});
    const auto stale = [&] {
        const auto saved = f.state();
        const auto r = f.panel.execute(f.context, Origin::Assistant, old_request);
        CHECK(r.verdict == Verdict::Stale && !r.changed);
        CHECK(f.state() == saved);
    };
    stale();
    f.apply(Inbetween{7}, Origin::Assistant);
    const auto replaced = f.state();
    const auto new_pixels = readback(f);
    CHECK(new_pixels != held_pixels);
    for (std::size_t i = 0; i < new_pixels.size(); ++i) {
        const auto frame = i / (32 * 32) + 1;
        if (frame != 5) CHECK(held_pixels[i] == first_pixels[i]);
        if (frame != 7) CHECK(new_pixels[i] == held_pixels[i]);
    }
    CHECK(replaced.undo == extended.undo + 1);
    CHECK(extended.sheet.rows[6].drawing == extended.sheet.rows[16].drawing);
    CHECK(replaced.sheet.rows[6].drawing != replaced.sheet.rows[16].drawing);
    for (Frame i = 0; i < 24; ++i)
        if (i != 6) CHECK(replaced.sheet.rows[i] == extended.sheet.rows[i]);
    CHECK(f.panel.alpha(f.context, 7, 24, 24) == 32768);
    CHECK(f.panel.alpha(f.context, 17, 24, 24) == 0);
    f.apply(ex::Undo{});
    CHECK(f.state().sheet == extended.sheet && f.state().timing == extended.timing);
    CHECK(readback(f) == held_pixels);
    CHECK(f.panel.alpha(f.context, 7, 24, 24) == 0);
    f.apply(ex::Undo{});
    CHECK(f.state().sheet == before.sheet && f.state().timing == before.timing);
    CHECK(readback(f) == first_pixels);
    CHECK(f.state().redo == 2 && f.state().revision > replaced.revision);
    stale();
    f.apply(ex::Redo{});
    f.apply(ex::Redo{});
    CHECK(f.state().sheet == replaced.sheet && f.state().timing == replaced.timing);
    CHECK(readback(f) == new_pixels);
    CHECK(f.panel.alpha(f.context, 7, 24, 24) == 32768);
    CHECK(f.session.document().target() == original && f.session.document().undo_depth() == depth);
}

void original_and_blank() {
    Fixture f;
    f.ink(4, 4, 21341);
    f.apply(Opening{true});
    const auto first = f.state().opening;
    const auto make = f.request(Create{{9, {25, 1}}, first});
    f.ink(15, 15);
    CHECK(f.panel.execute(f.context, Origin::Assistant, make).verdict == Verdict::Stale);
    f.reject(Create{}, Verdict::Stale);
    f.apply(make.command);
    CHECK(f.panel.alpha(f.context, 1, 4, 4) == 21341);
    CHECK(f.panel.alpha(f.context, 1, 15, 15) == 0);
    CHECK(f.panel.alpha(f.context, 9, 15, 15) == 65535);
    CHECK(f.state().sheet.rows.back().drawing != first);
    CHECK(!f.panel.alpha(f.context, 0, 0, 0) && !f.panel.alpha(f.context, 1, 32, 0));
    f.apply(Blank{4});
    CHECK(f.panel.alpha(f.context, 4, 4, 4) == 0);
    f.reject(Key{4});
    f.reject(Reuse{4, 1});
    f.reject(ex::Retime{1, 9, ex::Notation::Counts, {5, 4}});
    f.apply(Pending{4});
    CHECK(!f.panel.alpha(f.context, 4, 4, 4));
    f.apply(Inbetween{4});
    const auto id = f.state().sheet.rows[3].drawing;
    f.ink(26, 10);
    f.apply(Key{4});
    CHECK(f.state().sheet.rows[3] == ex::Slot{Kind::Key, id, 4});
    CHECK(f.panel.alpha(f.context, 4, 26, 10) == 0);
    f.reject(Blank{4});
    f.reject(Pending{4});
    f.apply(ex::Hold{9, 7, 3});
    CHECK(f.state().timing.back() == ex::Run{7, 3, Kind::Key, f.state().sheet.rows[8].drawing, 9});
    f.apply(ex::Hold{9, 8, 2});
    CHECK(f.state().sheet.rows[6] == ex::Slot{});
    f.apply(Reuse{7, 8});
    CHECK(f.state().sheet.rows[6].drawing == f.state().sheet.rows[7].drawing);
    CHECK(f.state().sheet.rows[6].source == 7 && f.state().sheet.rows[7].source == 9);
    CHECK(f.state().timing.back().first == 8 && f.state().timing.back().count == 2);
    f.apply(Inbetween{7});
    CHECK(f.panel.alpha(f.context, 7, 26, 10) == 65535);
    CHECK(f.panel.alpha(f.context, 8, 26, 10) == 0);
}

void retime_partitions() {
    Fixture f;
    f.apply(Create{{10, {24'000, 1001}}});
    f.apply(Inbetween{4});
    const auto start = f.state();
    for (Frame a = 1; a <= 8; ++a) {
        for (Frame b = 1; b < 10 - a; ++b) {
            const Frame c = 10 - a - b;
            f.apply(ex::Retime{1, 10, ex::Notation::Counts, {a, b, c}});
            const auto counted = f.state();
            CHECK(counted.pending.empty() && counted.sheet.range == start.sheet.range);
            CHECK(counted.timing.size() == 3 && counted.timing[0].count == a &&
                  counted.timing[1].count == b && counted.timing[2].count == c);
            CHECK(counted.sheet.rows[0] == start.sheet.rows[0]);
            CHECK(counted.sheet.rows[9] == start.sheet.rows[9]);
            for (Frame i = 0; i < 10; ++i) {
                const auto& slot = counted.sheet.rows[i];
                CHECK(slot.source && slot.source <= 10);
                const auto& anchor = counted.sheet.rows[slot.source - 1];
                CHECK(slot.drawing == anchor.drawing && anchor.kind != Kind::Hold);
                if (i < a) CHECK(slot.source == 1);
                else if (i < a + b) CHECK(anchor.kind == Kind::Inbetween);
                else CHECK(slot.source == 10);
            }
            f.apply(ex::Undo{});
            CHECK(f.state().sheet == start.sheet);
            f.apply(ex::Retime{1, 10, ex::Notation::Starts, {1, a + 1, a + b + 1}});
            CHECK(f.state().sheet == counted.sheet);
            f.apply(ex::Undo{});
        }
    }
    f.reject(ex::Retime{1, 10, ex::Notation::Counts, {3, 4, 2}});
    f.reject(ex::Retime{1, 10, ex::Notation::Starts, {1, 4, 4}});
    f.apply(Protect{4});
    f.reject(ex::Retime{1, 10, ex::Notation::Counts, {4, 3, 3}});
    f.apply(ex::Retime{1, 10, ex::Notation::Counts, {3, 4, 3}});
    f.reject(ex::Retime{2, 10, ex::Notation::Counts, {6, 3}});
    f.reject(ex::Hold{4, 1, 4});
    f.reject(Blank{4});
    CHECK(f.state().sheet.rows[3].kind == Kind::Manual);
}

void layer_and_history() {
    Fixture f;
    f.reject(Setup{0});
    f.reject(Create{{ex::Sheet::max_rows + 1}});
    f.reject(Create{{12, {24, 0}}});
    f.reject(Select{1});
    f.apply(Create{});
    f.ink(8, 8);
    f.apply(Inbetween{2});
    const auto saved = f.state();
    const auto old = f.request(Blank{3});
    CHECK(f.session.create_layer(f.context.target) == Verdict::Ready);
    CHECK(!f.panel.inspect(f.context));
    CHECK(f.panel.execute(f.context, Origin::Human, old).verdict == Verdict::Stale);
    f.sync();
    CHECK(f.state().sheet.rows.empty());
    f.apply(Create{{1}});
    CHECK(f.state().sheet.rows.size() == 1 && !f.state().left && !f.state().right);
    CHECK(f.state().sheet.rows[0].drawing == saved.sheet.rows[0].drawing);
    CHECK(f.panel.alpha(f.context, 1, 8, 8) == 0);
    CHECK(f.session.select_layer(f.context.target, saved.target.layer) == Verdict::Ready);
    f.sync();
    CHECK(f.state().sheet == saved.sheet && f.state().undo == saved.undo);
    CHECK(f.panel.alpha(f.context, 2, 8, 8) == 65535);
    CHECK(f.panel.execute(f.context, Origin::Human, old).verdict == Verdict::Stale);

    CHECK(f.session.set_locked(f.context.target, true) == Verdict::Ready);
    f.sync();
    f.reject(Inbetween{2});
    f.reject(ex::Undo{});
    f.apply(Select{2});
    CHECK(f.session.set_locked(f.context.target, false) == Verdict::Ready);
    CHECK(f.session.set_visible(f.session.document().target(), false) == Verdict::Ready);
    f.sync();
    f.reject(Key{5});
    CHECK(f.session.set_visible(f.context.target, true) == Verdict::Ready);
    f.sync();
    f.context.busy = true;
    f.reject(Key{6}, Verdict::Busy);
    f.context.busy = false;
    CHECK(f.session.mapped_ink({Event::Begin, 3, {28, 23, 65535, true}}, {}).verdict == Verdict::Ready);
    f.reject(Inbetween{2}, Verdict::Busy);
    CHECK(f.session.mapped_ink({Event::Cancel, 3, {}}, {}).verdict == Verdict::Ready);
    CHECK(f.panel.alpha(f.context, 2, 28, 23) == 0);
    auto invalid = f.request(Inbetween{2});
    invalid.version = 2;
    CHECK(f.panel.execute(f.context, Origin::Human, invalid).verdict == Verdict::Invalid);
    invalid.version = 1;
    CHECK(f.panel.execute(f.context, static_cast<Origin>(-1), invalid).verdict == Verdict::Invalid);
    CHECK(f.state().sheet == saved.sheet);
    const auto doc = f.session.document().target();
    for (std::size_t i = 0; i < ex::Sheet::max_history + 12; ++i) f.apply(Inbetween{2});
    const auto end = f.state();
    CHECK(end.undo == ex::Sheet::max_history);
    for (std::size_t i = 0; i < ex::Sheet::max_history; ++i) {
        f.apply(ex::Undo{});
        CHECK(f.panel.alpha(f.context, 2, 8, 8) == 65535);
        CHECK(f.panel.alpha(f.context, 1, 8, 8) == 0);
    }
    f.reject(ex::Undo{});
    CHECK(f.state().redo == ex::Sheet::max_history);
    f.apply(ex::Redo{});
    f.apply(Inbetween{2});
    CHECK(f.state().sheet.rows[1].drawing > end.sheet.rows[1].drawing);
    CHECK(f.state().redo == 0 && f.session.document().target() == doc);
    f.reject(ex::Redo{});
}

void restore_setup() {
    Fixture f;
    const Setup chosen{18, {25, 1}};
    f.apply(Create{chosen});
    f.apply(ex::Undo{});
    f.apply(Setup{23, {30, 1}});
    CHECK(f.state().redo == 1 && f.state().setup.frames == 23);
    f.apply(ex::Redo{});
    CHECK(f.state().setup == chosen && f.state().sheet.rows.size() == chosen.frames);
    f.apply(ex::Undo{});
    f.apply(Setup{1});
    f.reject(Opening{true});
    f.apply(Setup{3});
    f.apply(Opening{true});
    const auto opening = f.state().opening;
    f.reject(Setup{1});
    f.reject(ex::Redo{});
    f.apply(Opening{false, opening});
    f.apply(Opening{true});
    CHECK(f.state().opening != opening);
    f.reject(Opening{false, opening}, Verdict::Stale);
    f.reject(Create{{3}, opening}, Verdict::Stale);
    f.apply(Create{{3}, f.state().opening});
    CHECK(f.state().redo == 0);
    CHECK(f.state().sheet.rows.front().drawing != f.state().sheet.rows.back().drawing);
    CHECK(f.panel.alpha(f.context, 1, 4, 4) == 0);
    f.ink(4, 4);
    f.apply(Inbetween{2});
    CHECK(f.panel.alpha(f.context, 1, 4, 4) == 0 && f.panel.alpha(f.context, 2, 4, 4) == 65535);
}

void clock_boundaries() {
    for (ex::Rate rate : {ex::Rate{24, 1}, {24'000, 1001}, {1, 1}, {1000, 1}}) {
        Fixture f;
        CHECK(!f.panel.sample(f.context, 0));
        f.apply(Create{{ex::Sheet::max_rows, rate}});
        f.apply(Inbetween{4});
        f.apply(ex::Hold{4, 4, 3});
        f.apply(Blank{8});
        const auto before = f.state();
        for (Frame i = 0; i < before.sheet.rows.size(); ++i) {
            const auto boundary = (std::uint64_t{i} * 1'000'000 * rate.denominator + rate.numerator - 1)
                                  / rate.numerator;
            const auto v = f.panel.sample(f.context, boundary);
            CHECK(v && v->local == i + 1 && v->slot == before.sheet.rows[i]);
            if (i) CHECK(f.panel.sample(f.context, boundary - 1)->local == i);
            const auto rounded_ms = (boundary + 999) / 1000;
            CHECK(f.panel.sample(f.context, rounded_ms * 1000)->local == i + 1);
        }
        CHECK(f.panel.sample(f.context, std::numeric_limits<std::uint64_t>::max())->local ==
              ex::Sheet::max_rows);
        CHECK(f.state() == before);
    }
}

void catalog_examples() {
    const auto catalog = assistant::parse(operations_json());
    const auto& ops = catalog.at("operations").obj();
    const auto& examples = catalog.at("examples").list();
    CHECK(ops.size() == std::variant_size_v<Command>);
    std::optional<Snapshot> reference;
    for (Origin origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        Fixture f;
        std::set<std::string_view> executed;
        for (const auto& example : examples) {
            const auto request = decode(assistant::dump(example));
            CHECK(request);
            const auto name = operation_id(request->command);
            CHECK(name == example.at("operation").str());
            const auto& spec = ops.at(std::string(name));
            CHECK(!spec.at("purpose").str().empty());
            CHECK(catalog.at("history").has(spec.at("history").str()));
            const auto& arguments = spec.at("args");
            CHECK(arguments.obj().size() == example.at("args").obj().size());
            for (const auto& [key, _] : example.at("args").obj()) CHECK(arguments.has(key));
            executed.insert(name);
            const auto result = f.panel.execute(f.context, origin, *request);
            CHECK(result.verdict == Verdict::Ready && result.changed);
        }
        CHECK(executed.size() == ops.size());
        const auto& expected = catalog.at("example_result");
        const auto s = f.state();
        CHECK(s.revision == expected.at("revision").u64());
        CHECK(s.undo == expected.at("undo").u64() && s.redo == expected.at("redo").u64());
        CHECK(s.selected == expected.at("selected").u64());
        CHECK(s.radius == expected.at("radius").u64());
        CHECK(s.pending.size() == expected.at("pending").list().size());
        for (std::size_t i = 0; i < s.pending.size(); ++i)
            CHECK(s.pending[i] == expected.at("pending").list()[i].u64());
        if (reference) CHECK(*reference == s);
        reference = s;
        CHECK(f.session.document().undo_depth() == 0 && !f.workspace.unsaved());
    }

    auto sample = examples.front();
    for (auto name : {"version", "operation", "expected", "revision", "args"}) {
        auto item = sample;
        item.obj().erase(name);
        CHECK(!decode(assistant::dump(item)));
    }
    for (const auto& bad : {"null", "{}", "[", "{\"version\":1,\"version\":1}"}) CHECK(!decode(bad));
    for (assistant::Json bad : {assistant::Json(false), assistant::Json(-1), assistant::Json("24"),
                               assistant::Json(nullptr), assistant::Json(assistant::Number{"1.5"}),
                               assistant::Json(assistant::Number{"4294967296"})}) {
        auto item = sample;
        item["args"]["frames"] = bad;
        CHECK(!decode(assistant::dump(item)));
    }
    sample["args"]["locked"] = false;
    CHECK(!decode(assistant::dump(sample)));
    sample = examples[6];
    sample["origin"] = "Human";
    CHECK(!decode(assistant::dump(sample)));
    sample = examples[8];
    sample["args"]["notation"] = "other";
    CHECK(!decode(assistant::dump(sample)));
    sample = examples.front();
    sample["version"] = 2;
    CHECK(!decode(assistant::dump(sample)));
    sample["version"] = 1;
    sample["expected"]["document"] = std::numeric_limits<std::uint64_t>::max();
    CHECK(decode(assistant::dump(sample))->expected.document == std::numeric_limits<std::uint64_t>::max());
}

} // namespace slopigment::studio::dockui::timeline::tests

int main() {
    using namespace slopigment::studio::dockui::timeline::tests;
    try {
        auto panel = slopigment::studio::dockui::make_timeline();
        assert(panel && panel->title() == u8"タイムライン");
        catalog_examples();
        keyed_interval();
        original_and_blank();
        retime_partitions();
        layer_and_history();
        restore_setup();
        clock_boundaries();
        ui_tests();
    } catch (const assistant::Failure& e) {
        std::cerr << e.code << ' ' << e.path << ' ' << e.message << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
