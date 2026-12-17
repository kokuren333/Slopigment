// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include <limits>

namespace sprite_tests {
void explicit_mode() {
    Fixture f;
    CHECK(f.panel && f.panel->title() == u8"スプライト");
    CHECK(!f.sprite.document() && !f.state().active);
    CHECK(f.apply("sprite.stroke",{0,0}).verdict == Verdict::Invalid);
    CHECK(f.render().controls.size() == 1);
    f.click("sprite.enter");
    CHECK(f.state().active && f.doc().width() == 16 && f.doc().height() == 16);
    CHECK(f.doc().palette().size() == 6 && f.doc().transparent_index() == 0);
    CHECK(f.doc().tile_count() == 0 && f.doc().revision() == 0);
    f.activate("sprite.stroke");
    CHECK(f.pixel(7,7) == 1 && f.state().undo == 1);
    const auto saved = f.doc().save();
    f.click("sprite.leave");
    CHECK(!f.state().active && f.render().controls.size() == 1);
    CHECK(f.apply("sprite.resize",{10,12}).verdict == Verdict::Invalid);
    f.activate("sprite.enter");
    CHECK(f.doc().save() == saved && f.state().undo == 1);
    f.activate("sprite.undo");
    CHECK(f.pixel(7,7) == 0 && f.state().redo == 1);
    f.activate("sprite.redo");
    CHECK(f.pixel(7,7) == 1 && f.state().undo == 1);
    CHECK(f.context.target == f.session.document().target() && !f.workspace.unsaved());
    CHECK(f.session.document().undo_depth() == 0 && f.session.document().redo_depth() == 0);
}

void catalog_examples() {
    const auto catalog = assistant::parse(sprite_operations_json());
    const auto version = catalog.at("version").as_int();
    assert(version == 1);
    std::set<std::string> operations;
    for (const auto& op : catalog.at("operations").list()) {
        CHECK(operations.insert(op.at("id").str()).second);
        CHECK(op.at("args").array() && !op.at("purpose").str().empty());
    }
    sprite::Archive first;
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        Fixture f;
        std::set<std::string> executed;
        const auto& example = catalog.at("example");
        for (const auto& step : example.at("steps").list()) {
            const auto& op = step.list()[0].str();
            executed.insert(op);
            std::vector<int> args;
            for (const auto& arg : step.list()[1].list()) args.push_back(arg.as_int());
            const auto before = f.state().sequence;
            const SpriteCommand command{f.context.target,before,op,args,std::uint32_t(version)};
            const auto result = f.sprite.apply(f.context,origin,command);
            CHECK(result.verdict == Verdict::Ready && result.consumed && result.changed);
            CHECK(f.state().sequence == before+1);
            CHECK(f.sprite.apply(f.context,origin,command).verdict == Verdict::Stale);
        }
        CHECK(operations == executed);
        const auto& expected = example.at("expected");
        const auto& size = expected.at("size_px").list();
        CHECK(f.doc().width() == size[0].as_int() && f.doc().height() == size[1].as_int());
        CHECK(f.state().frames == expected.at("frames").as_int());
        CHECK(f.state().selected == expected.at("selected").as_int());
        CHECK(f.state().undo == expected.at("undo").u64() && f.state().redo == expected.at("redo").u64());
        const auto& pixel = expected.at("pixel").list();
        const auto& channels = expected.at("rgb").list();
        const auto value = f.doc().palette()[std::size_t(f.state().selected)];
        CHECK(value.r == channels[0].as_int() && value.g == channels[1].as_int() && value.b == channels[2].as_int());
        for (int i = 0; i < f.state().frames; ++i)
            CHECK(f.pixel(pixel[0].as_int(),pixel[1].as_int(),i) == pixel[2].as_int());
        if (first.empty()) first = f.doc().save();
        CHECK(first == f.doc().save());
    }
}

void limited_palette() {
    Fixture f;
    f.run("sprite.enter");
    const auto palette = f.doc().palette();
    CHECK(palette[0].a == 0);
    for (int i = 1; i <= 5; ++i) {
        const auto p = palette[std::size_t(i)];
        const auto last = palette[std::size_t(i-1)];
        auto light = [](auto p) { return 2126*p.r + 7152*p.g + 722*p.b; };
        CHECK(p.a == 255 && light(p) > light(last));
        f.run("sprite.palette.select",{i});
        f.run("sprite.stroke",{i,1,i,3});
    }
    const auto saved = f.doc().save();
    CHECK(contains(f.render(),u8"使用 5/5 色"));
    f.run("sprite.pick",{2,2});
    CHECK(f.state().selected == 2 && f.doc().save() == saved);
    f.run("sprite.stroke",{14,4});
    CHECK(f.pixel(14,4) == 2 && f.doc().palette().size() == 6);
    f.run("sprite.pick",{0,0});
    f.run("sprite.stroke",{1,1,1,3});
    CHECK(f.pixel(1,1) == 0 && contains(f.render(),u8"使用 4/5 色"));
    CHECK(f.doc().transparent_index() == 0);
    CHECK(f.apply("sprite.palette.color",{0,0,0,0}).verdict == Verdict::Invalid);
}

void shared_recolor() {
    Fixture f;
    f.run("sprite.enter");
    f.run("sprite.palette.color",{2,19,24,31});
    f.run("sprite.palette.color",{3,19,24,31});
    f.run("sprite.palette.select",{2});
    f.run("sprite.stroke",{1,2,3,2});
    f.run("sprite.palette.select",{3});
    f.run("sprite.stroke",{1,3,3,3});
    f.run("sprite.frame.duplicate");
    f.run("sprite.palette.select",{2});
    f.run("sprite.stroke",{15,15});
    f.run("sprite.frame.duplicate");
    f.run("sprite.palette.select",{0});
    f.run("sprite.stroke",{1,2,3,2});
    f.run("sprite.stroke",{15,15});
    f.run("sprite.tab",{1});
    f.run("sprite.palette.select",{2});
    CHECK(contains(f.render(),u8"使用 2 / 3 コマ"));
    const auto depth = f.state().undo;
    std::array<std::vector<sprite::Rgba>,3> images;
    std::array<std::vector<sprite::Index>,3> sources;
    for (int i = 0; i < 3; ++i) {
        images[i] = rendered_frame(f,i);
        sources[i] = indices(f,i);
    }
    f.tools.foreground = color::from_srgb8({49,137,172,255});
    f.click("sprite.palette.color");
    CHECK(f.state().undo == depth+1);
    const sprite::Rgba change{49,137,172,255};
    CHECK(f.doc().palette()[2] == change && f.doc().palette()[3] == sprite::Rgba{19,24,31,255});
    int affected = 0;
    for (int i = 0; i < 3; ++i) {
        CHECK(indices(f,i) == sources[i]);
        const auto result = rendered_frame(f,i);
        for (std::size_t j = 0; j < result.size(); ++j) {
            CHECK(result[j] == (sources[i][j] == 2 ? change : images[i][j]));
            affected += result[j] != images[i][j];
        }
    }
    CHECK(affected == 7);
    f.run("sprite.undo");
    for (int i = 0; i < 3; ++i) CHECK(images[i] == rendered_frame(f,i));
    f.run("sprite.redo");
    CHECK(f.doc().palette()[2] == change);
}

void permutations() {
    Fixture f;
    f.run("sprite.enter");
    f.run("sprite.resize",{35,33});
    for (int i = 1; i < 6; ++i) {
        f.run("sprite.palette.select",{i});
        f.run("sprite.stroke",{i,i,34,32-i});
    }
    f.run("sprite.frame.duplicate");
    f.run("sprite.stroke",{0,32});
    f.run("sprite.palette.color",{3,20,40,51});
    f.run("sprite.palette.color",{4,20,40,51});
    const auto first = f.doc().save();
    const auto original = sprite::Document::load(first);
    const auto depth = f.state().undo;
    const auto slots = f.state().slots;
    std::array<int,6> map{0,1,2,3,4,5};
    std::size_t accepted = 0;
    do {
        std::array<int,6> inverse{};
        for (int i = 0; i < 6; ++i) inverse[map[i]] = i;
        for (auto op : {"sprite.palette.reorder"sv,"sprite.palette.remap"sv}) {
            const auto& mapping = op == "sprite.palette.remap"sv ? map : inverse;
            const SpriteCommand cmd{f.context.target,f.state().sequence,std::string(op),
                                    {mapping.begin(),mapping.end()}};
            const auto result = f.sprite.apply(f.context,Origin::Automation,cmd);
            if (map[0] != 0) {
                CHECK(result.verdict == Verdict::Invalid && !result.changed);
            } else {
                ++accepted;
                CHECK(result.verdict == Verdict::Ready && result.changed == (map != slots));
                CHECK(f.state().selected == map[5] && f.state().slots == map);
                CHECK(f.state().undo == depth+int(map != slots));
                CHECK(f.doc().transparent_index() == 0);
                for (int k = 0; k < 6; ++k) CHECK(f.doc().palette()[map[k]] == original->palette()[k]);
                for (int i = 0; i < 2; ++i) {
                    const auto cell = f.cell(i);
                    CHECK(f.doc().frames()[i] == original->frames()[i]);
                    CHECK(rendered_frame(f,i) == original->preview(cell.frame,35,33));
                    auto wanted = original->indices(cell,{0,0,35,33}).indices;
                    for (auto& index : wanted) index = static_cast<sprite::Index>(map[index]);
                    CHECK(wanted == indices(f,i));
                }
                if (map != slots) {
                    const auto permuted = f.doc().save();
                    f.run("sprite.undo");
                    CHECK(f.doc().save() == first && f.state().selected == 5);
                    f.run("sprite.redo");
                    CHECK(f.doc().save() == permuted);
                    f.run("sprite.undo");
                }
            }
            CHECK(f.doc().save() == first && f.state().undo == depth);
        }
    } while (std::next_permutation(map.begin(),map.end()));
    CHECK(accepted == 240);
}

void history_budget() {
    Fixture f;
    f.run("sprite.enter");
    f.run("sprite.resize",{8,11});
    // Mixed native edits and grouped exchanges, including both sides of
    // the history cap. Compare the full logical state at each boundary.
    struct Snapshot {
        std::array<int,6> slots;
        std::vector<sprite::Rgba> palette;
        std::vector<sprite::Index> pixels;
        int width, height;
        bool operator==(const Snapshot&) const = default;
    };
    const auto observe = [&] {
        return Snapshot{f.state().slots,{f.doc().palette().begin(),f.doc().palette().end()},indices(f),
                        f.doc().width(),f.doc().height()};
    };
    std::vector<Snapshot> snapshots{observe()};
    for (int k = 0; k < 26; ++k) {
        f.run("sprite.palette.color",{1,8+k,30,60});
        snapshots.push_back(observe());
        f.run("sprite.palette.remap",{0,3,1,2,4,5});
        snapshots.push_back(observe());
        f.run("sprite.resize",{9+k,10+k});
        snapshots.push_back(observe());
        f.run("sprite.palette.select",{4+k%2});
        f.run("sprite.stroke",{8+k,9+k});
        snapshots.push_back(observe());
        CHECK(snapshots.back() != snapshots[snapshots.size()-2]);
    }
    const std::size_t depth = sprite::Document::max_history;
    CHECK(f.state().undo == depth);
    for (std::size_t i = 0; i < depth; ++i) {
        f.run("sprite.undo");
        CHECK(observe() == snapshots[snapshots.size()-i-2]);
    }
    CHECK(!f.state().undo && f.state().redo == depth);
    CHECK(f.apply("sprite.undo").verdict == Verdict::Invalid);
    while (f.state().redo) {
        f.run("sprite.redo");
        CHECK(observe() == snapshots[snapshots.size()-f.state().redo-1]);
    }
    f.run("sprite.undo");
    f.run("sprite.undo");
    CHECK(f.state().redo == 2);
    f.run("sprite.frame.duplicate");
    CHECK(!f.state().redo);
    f.run("sprite.undo");
    CHECK(f.state().frames == 1 && f.state().frame == 0);
    f.run("sprite.redo");
    CHECK(f.state().frames == 2 && f.state().frame == 1);
}

void invalid_requests() {
    Fixture f;
    f.run("sprite.enter");
    f.run("sprite.stroke",{1,2});
    f.run("sprite.undo");
    const auto state = f.state();
    const auto saved = f.doc().save();
    const auto reject = [&](std::string_view op, List args) {
        const auto result = f.apply(op,args);
        CHECK(result.verdict == Verdict::Invalid && !result.changed && !result.message.empty());
    };
    const int big = std::numeric_limits<int>::max();
    reject("sprite.stroke",{1,1,2});
    reject("sprite.stroke",{1,1,2,2,16,0});
    reject("sprite.stroke",{0,-1});
    reject("sprite.stroke",{big,big});
    reject("sprite.stroke",{});
    reject("sprite.protect",{2});
    reject("sprite.grid",{0,1});
    reject("sprite.tab",{5});
    reject("sprite.pick",{0,16});
    reject("sprite.cursor",{16,0});
    reject("sprite.palette.select",{-1});
    reject("sprite.palette.select",{6});
    reject("sprite.palette.color",{1,1,-1,0});
    reject("sprite.palette.color",{1,1,1,256});
    reject("sprite.palette.color",{0,12,23,45});
    reject("sprite.palette.remap",{0,0,2,3,4,5});
    reject("sprite.palette.reorder",{0,1,2,3,4,-1});
    reject("sprite.palette.remap",{0,1,2,3,big,5});
    reject("sprite.palette.reorder",{0,1,2,3,4});
    reject("sprite.palette.reorder",{0,1,2,3,4,5,6});
    reject("sprite.size.draft",{12,12});
    reject("sprite.resize",{1,0});
    reject("sprite.resize",{129,128});
    reject("sprite.frame.select",{1});
    reject("sprite.frame.duplicate",{1});
    reject("sprite.proof.shadows",{3});
    reject("sprite.undo",{1});
    reject("sprite.leave",{3});
    reject("sprite.unknown",{});
    const SpriteCommand wrong{f.context.target,state.sequence,"sprite.leave",{},2};
    CHECK(f.sprite.apply(f.context,Origin::Assistant,wrong).verdict == Verdict::Invalid);
    CHECK(f.apply("sprite.leave",{},static_cast<Origin>(20)).verdict == Verdict::Invalid);
    std::vector<int> long_stroke(8194);
    CHECK(f.sprite.apply(f.context,Origin::Assistant,
                         {f.context.target,state.sequence,"sprite.stroke",long_stroke}).verdict == Verdict::Invalid);
    CHECK(!f.apply("sprite.palette.reorder",{0,1,2,3,4,5}).changed);
    CHECK(!f.apply("sprite.palette.remap",{0,1,2,3,4,5}).changed);
    CHECK(!f.apply("sprite.resize",{16,16}).changed);
    CHECK(!f.apply("sprite.enter").changed);
    CHECK(f.doc().save() == saved && f.state() == state);
    f.run("sprite.redo");
    CHECK(f.pixel(1,2) == 1);
    for (int i = 1; i < SpritePanel::max_frames; ++i) f.run("sprite.frame.duplicate");
    CHECK(f.state().frames == SpritePanel::max_frames);
    reject("sprite.frame.duplicate",{});
}
} // namespace sprite_tests

int main() {
    using namespace sprite_tests;
    explicit_mode();
    catalog_examples();
    limited_palette();
    shared_recolor();
    permutations();
    history_budget();
    invalid_requests();
    interactions();
    sprite_tests::rendering();
    std::cout << "dock_sprite passed\n";
}
