// SPDX-License-Identifier: Apache-2.0
#include "modules/aiprompt/module.hpp"
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <array>
#include <limits>
#include <set>
#include <type_traits>
#include <utility>



namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::aiprompt;

static_assert(!std::is_copy_constructible_v<PromptEditor>);
constexpr Consent quota{true, Usage::Quota};
constexpr std::string_view prompt = "窓の影を青く。\n輪郭は細く、記号も残す「 $ & | ' \" 」";

Catalog offers() {
    return {"試験先甲", 7, {
        {Path::CodexDirect, "line", "線", Usage::Quota, true, {"small", "large"}, "small", {}, "最大2枠"},
        {Path::GptImage, "color", "色", Usage::Paid, true, {}, {}, {}},
        {Path::ComfyUI, "tone", "調子", Usage::NoCharge, true, {}, {}, "tone-v2"}
    }};
}

Options choice(const core::Document& doc, Mode mode = Mode::Consult,
               Path path = Path::CodexDirect, Scope scope = Scope::SelectedLayer) {
    Options o;
    o.target = doc.target();
    o.mode = mode;
    o.path = path;
    if (path == Path::GptImage) {
        o.model = "color";
    } else if (path == Path::ComfyUI) {
        o.model = "tone";
        o.workflow = "tone-v2";
    } else {
        o.model = "line";
        o.effort = "large";
    }
    o.context.scope = scope;
    if (scope == Scope::Rectangle || scope == Scope::Mask) o.context.region = {1, 1, 4, 3};
    if (scope == Scope::Mask) o.context.mask = {255, 0, 128, 0, 1, 254};
    return o;
}

void draft(PromptEditor& editor, const core::Document& doc) {
    CHECK(editor.set_text(prompt));
    CHECK(editor.set_catalog(offers()));
    CHECK(editor.configure(choice(doc)));
}

RequestId approved(PromptEditor& editor, const core::Document& doc) {
    const auto id = editor.prepare(doc);
    CHECK(id && editor.approve(id, quota));
    return id;
}

void edit_multiline() {
    PromptEditor e;
    core::Document doc(1, 6, 4);
    draft(e, doc);
    const auto old = approved(e, doc);
    CHECK(e.select(e.text().size(), 0) && e.begin_composition());
    CHECK(!e.begin_composition() && !e.move(Move::Home) && !e.select(0, 0));
    CHECK(!e.insert("\n") && !e.backspace() && !e.erase_forward() && !e.set_text("他"));
    CHECK(!e.dispatch(old, doc) && !e.prepare(doc) && !e.review());
    CHECK(!e.commit_composition("\xf0") && e.composing() && e.text() == prompt);
    CHECK(e.cancel_composition() && !e.cancel_composition());
    CHECK(e.begin_composition() && e.commit_composition("は"));
    CHECK(e.text() == "は" && !e.composing() && !e.commit_composition("ら"));
    CHECK(e.insert("\u309a") && e.insert("\n") && e.insert("\U00020b9f"));
    const std::string whole = "は\u309a\n\U00020b9f";
    CHECK(e.text() == whole && e.phase() == Phase::Draft && !e.review());
    const auto id = approved(e, doc);
    auto request = e.dispatch(id, doc);
    CHECK(request && request->review->text == whole && !e.dispatch(id, doc));
    CHECK(e.report(id, doc.target(), Report::Completed));
    for (const auto nl : {"\r\n", "\r", "\n"}) {
        CHECK(e.set_text(std::string("は\u309a") + nl + "\U00020b9f") && e.text() == whole);
        for (std::size_t i = 0; i <= whole.size(); ++i)
            CHECK(e.select(i, i) == (i == 0 || i == 6 || i == 7 || i == 11));
        CHECK(e.backspace() && e.text() == "は\u309a\n");
        CHECK(e.backspace() && e.text() == "は\u309a");
        CHECK(e.backspace() && e.text().empty() && !e.backspace());
        CHECK(e.set_text(whole) && e.select(0, 0));
        CHECK(e.erase_forward() && e.text() == "\n\U00020b9f");
        CHECK(e.erase_forward() && e.text() == "\U00020b9f");
        CHECK(e.erase_forward() && e.text().empty() && !e.erase_forward());
    }

    CHECK(e.set_text("藍白\r\nabc\r春"));
    CHECK(e.move(Move::Up) && e.selection() == Selection{8, 8});
    CHECK(e.move(Move::Up) && e.selection().caret == 3);
    CHECK(e.move(Move::End) && e.move(Move::Down) && e.selection().caret == 9);
    CHECK(e.move(Move::Home, true) && e.selection() == Selection{9, 7});
    CHECK(e.insert("紺") && e.text() == "藍白\n紺c\n春");
    CHECK(e.move(Move::Left, true) && e.move(Move::Right) && e.selection() == Selection{10, 10});
    CHECK(e.move(Move::Right, true) && e.backspace() && e.text() == "藍白\n紺\n春");
    CHECK(e.insert(e.text().substr(0, 3)) && e.text() == "藍白\n紺藍\n春");
    CHECK(e.set_text("木\U000e0101") && e.backspace() && e.text().empty());
    CHECK(e.insert("ｶﾞ") && e.backspace() && e.text().empty());
    CHECK(e.set_text("青\n\u3099") && e.select(3, 3) && e.erase_forward());
    CHECK(e.text() == "青\u3099" && e.selection().caret == e.text().size());
}

void reject_bad_text() {
    PromptEditor e;
    core::Document doc(2, 8, 5);
    draft(e, doc);
    CHECK(e.select(6, 0));
    const auto id = approved(e, doc);
    const std::vector<std::string> bad = {
        std::string(1, '\0'), "\t", "\x1b", "\x7f", "\xc2\x80", "\xc2\x9f",
        "\x80", "\xc0\x80", "\xc1\xbf", "\xc2", "\xe3\x81", "\xe3x\x80",
        "\xe0\x9f\xbf", "\xed\xa0\x80", "\xed\xbf\xbf", "\xf0\x80\x80\x80",
        "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xff", "\u202e", "\ufeff"
    };
    for (const auto& bytes : bad) {
        CHECK(!e.insert("前" + bytes + "後") && !e.set_text(bytes));
        CHECK(e.selection() == Selection{6, 0} && e.text() == prompt);
    }
    CHECK(!e.dispatch(id, doc) && !e.select(0, std::numeric_limits<std::size_t>::max()));
    for (const auto blank : {"", "\n \r\n　", "\u00a0\u200b", "\u309a"}) {
        CHECK(e.set_text(blank) && !e.prepare(doc));
    }
    constexpr auto limit = PromptEditor::max_text_bytes;
    CHECK(e.set_text(std::string(limit - 3, 'x') + "風"));
    CHECK(e.prepare(doc) && !e.insert("x") && e.text().size() == limit);
    CHECK(e.select(limit, limit - 3) && !e.insert("\U00020001"));
    CHECK(e.selection() == Selection{limit, limit - 3} && e.insert("森"));
    CHECK(!e.set_text(std::string(limit + 1, 'y')) && e.text().ends_with("森"));
    CHECK(e.set_text("\xdf\xbf\xe0\xa0\x80\xed\x9f\xbf\xf4\x8f\xbf\xbf"));
}

void paths_and_scopes() {
    core::Document doc(3, 7, 5);
    PromptEditor e;
    draft(e, doc);
    // Scope bits in order: selected layer, text alone, rectangle, mask.
    struct Row { Mode mode; unsigned direct, generation; };
    for (const auto row : {Row{Mode::Consult, 15, 0}, Row{Mode::Redline, 13, 0},
                           Row{Mode::PartialEdit, 12, 12}, Row{Mode::FullRedraw, 1, 1},
                           Row{Mode::Collaborate, 13, 0}, Row{Mode::Generate, 0, 15}}) {
        for (auto path : {Path::Unselected, Path::CodexDirect, Path::GptImage, Path::ComfyUI}) {
            unsigned bits = path == Path::Unselected ? 0 : path == Path::CodexDirect
                ? row.direct : row.generation;
            for (auto scope : {Scope::SelectedLayer, Scope::TextOnly, Scope::Rectangle, Scope::Mask}) {
                const bool allowed = (bits & 1u) != 0;
                bits >>= 1;
                CHECK(e.configure(choice(doc, row.mode, path, scope)) == allowed);
                const auto id = e.prepare(doc);
                CHECK((id != 0) == allowed && !e.dispatch(id, doc));
                if (!allowed) continue;
                const auto review = e.review();
                CHECK(review->options.mode == row.mode && review->options.path == path);
                CHECK(review->options.context.scope == scope && review->text == prompt);
                CHECK(!e.approve(id, {}) && !e.approve(id, {true, Usage::Unknown}));
                CHECK(!e.approve(id, {false, review->usage}) && !e.dispatch(id, doc));
                CHECK(e.approve(id, {true, review->usage}));
                const auto request = e.dispatch(id, doc);
                CHECK(request && request->review == review && !e.dispatch(id, doc));
                CHECK(request->planes.size() == (scope == Scope::TextOnly ? 0u : 1u));
                if (!request->planes.empty())
                    CHECK(request->planes.front().alpha.size() == (scope == Scope::SelectedLayer ? 35u : 6u));
                CHECK(e.report(id, doc.target(), Report::Completed));
            }
        }
    }
    CHECK(!e.configure(choice(doc, static_cast<Mode>(-1))));
    CHECK(!e.configure(choice(doc, Mode::Consult, static_cast<Path>(-1))));
    CHECK(!e.configure(choice(doc, Mode::Consult, Path::CodexDirect, static_cast<Scope>(-1))));
}

void destination_and_model() {
    core::Document doc(4, 8, 5);
    PromptEditor e;
    auto o = choice(doc);
    CHECK(!e.configure(o) && !e.prepare(doc));
    auto a = offers();
    CHECK(e.set_text(prompt) && e.set_catalog(a));
    a.models.clear();
    CHECK(e.catalog().models.size() == 3 && e.catalog().models[0].default_effort == "small");
    for (const auto effort : {"", "unsupported"}) {
        o.effort = effort;
        CHECK(!e.configure(o) && !e.prepare(doc));
    }
    o.effort = "small";
    CHECK(e.configure(o));
    const auto old = approved(e, doc);
    const auto first = e.review();
    CHECK(first->destination == "試験先甲" && first->model_name == "線");
    CHECK(first->options.effort == "small" && first->options.model == "line");
    CHECK(first->catalog_revision == 7 && first->usage == Usage::Quota && first->usage_detail == "最大2枠");
    Catalog b{"試験先乙", 8, {
        {Path::CodexDirect, "text", "返答", Usage::NoCharge, false, {}, {}, {}}
    }};
    CHECK(e.set_catalog(b) && !e.dispatch(old, doc) && !e.prepare(doc));
    CHECK(!e.configure(o));
    o.model = "text";
    o.context.scope = Scope::TextOnly;
    CHECK(!e.configure(o));
    o.effort.clear();
    CHECK(e.configure(o));
    const auto id = e.prepare(doc);
    CHECK(id && id != old && !e.approve(id, quota));
    CHECK(e.approve(id, {true, Usage::NoCharge}));
    const auto reply = e.dispatch(id, doc);
    CHECK(reply && reply->planes.empty() && reply->review->destination == "試験先乙");
    CHECK(e.report(id, doc.target(), Report::Completed));
    o.context.scope = Scope::SelectedLayer;
    CHECK(!e.configure(o) && !e.configure(choice(doc, Mode::Generate, Path::GptImage)));
    CHECK(!e.prepare(doc) && first->options.model == "line");

    CHECK(e.set_catalog(offers()));
    auto w = choice(doc, Mode::Generate, Path::ComfyUI);
    w.workflow.clear();
    CHECK(!e.configure(w));
    w.workflow = "tone-v1";
    CHECK(!e.configure(w));
    auto image = choice(doc, Mode::Generate, Path::GptImage);
    CHECK(e.configure(image));
    const auto paid = e.prepare(doc);
    CHECK(paid && !e.approve(paid, quota) && !e.dispatch(paid, doc));
    CHECK(e.approve(paid, {true, Usage::Paid}));
    auto changed = offers();
    changed.models[1].usage = Usage::Unknown;
    CHECK(e.set_catalog(changed) && !e.dispatch(paid, doc) && !e.configure(image));
    for (int i = 0; i != 8; ++i) {
        auto bad = offers();
        if (i == 0) bad.destination = "宛先\n表示";
        if (i == 1) bad.models[0].id = "\xc0\x80";
        if (i == 2) bad.models[0].name = "　";
        if (i == 3) bad.models[0].efforts.push_back("small");
        if (i == 4) bad.models[0].default_effort = "removed";
        if (i == 5) bad.models.push_back(bad.models[0]);
        if (i == 6) bad.models[2].workflow.clear();
        if (i == 7) bad.destination.assign(129, 'z');
        CHECK(!e.set_catalog(bad) && e.catalog().models.empty() && !e.prepare(doc));
    }
}

void dab(core::Document& doc, int x, int y, std::uint16_t alpha) {
    const auto t = doc.target();
    CHECK(doc.ink(t, {Event::Begin, 1, {x, y, alpha, true}}, {1}).verdict == Verdict::Ready);
    CHECK(doc.ink(t, {Event::End, 1, {}}).committed);
}

void selective_planes() {
    core::Document doc(5, 7, 5);
    const auto reference = doc.target().layer;
    dab(doc, 1, 1, 65535);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto hidden = doc.target().layer;
    dab(doc, 3, 1, 24000);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto omitted = doc.target().layer;
    dab(doc, 1, 1, 45000);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto selected = doc.target().layer;
    dab(doc, 2, 1, 51000);
    const auto& ink = doc.layers().canvas(selected);
    CHECK(ink.alpha(2, 1) == 51000 && ink.alpha(3, 1) == 31875 && ink.alpha(3, 2) == 6375);
    CHECK(doc.layers().canvas(reference).alpha(2, 2) == 8192);
    const auto target = doc.target();
    const auto depth = doc.undo_depth();
    PromptEditor e;
    draft(e, doc);
    const auto full = approved(e, doc);
    auto layer = e.dispatch(full, doc);
    CHECK(layer && layer->planes.size() == 1 && layer->planes[0].layer == selected);
    const auto area = layer->review->options.context.region;
    CHECK(area.left == 0 && area.top == 0 && area.right == 7 && area.bottom == 5);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 7; ++x)
            CHECK(layer->planes[0].alpha[std::size_t(y * 7 + x)] == doc.layers().canvas(selected).alpha(x, y));
    CHECK(e.report(full, target, Report::Completed));

    auto partial = choice(doc, Mode::PartialEdit, Path::CodexDirect, Scope::Mask);
    partial.context.references = {reference};
    CHECK(e.configure(partial));
    auto id = approved(e, doc);
    const auto frozen = e.review();
    partial.context.references[0] = omitted;
    partial.context.mask.assign(6, 255);
    auto request = e.dispatch(id, doc);
    static_assert(std::is_const_v<std::remove_reference_t<decltype(*request)>>);
    static_assert(std::is_const_v<std::remove_reference_t<decltype(*frozen)>>);
    CHECK(request && request->review == frozen && frozen->options.target == target);
    CHECK(request->planes.size() == 2 && request->planes[0].layer == selected);
    CHECK(request->planes[1].layer == reference && frozen->options.context.mask[1] == 0);
    CHECK(request->planes[0].alpha == std::vector<std::uint16_t>{31875, 0, 16000, 0, 125, 6350});
    CHECK(request->planes[1].alpha == std::vector<std::uint16_t>{65535, 0, 0, 0, 32, 0});
    CHECK(doc.target() == target && doc.undo_depth() == depth && !doc.redo_depth());
    CHECK(e.insert("追記") && e.configure(partial) && !e.prepare(doc));
    CHECK(e.review() == frozen && e.text() != frozen->text);
    CHECK(doc.select_layer(doc.target(), omitted) == Verdict::Ready);
    dab(doc, 2, 1, 64000);
    CHECK(doc.select_layer(doc.target(), selected) == Verdict::Ready);
    dab(doc, 6, 4, 12000); // outside the rectangle
    dab(doc, 0, 3, 32000); // only (1,2) intersects the rectangle
    CHECK(ink.alpha(1, 2) > 6375 && ink.alpha(6, 4) == 12000);
    CHECK(e.report(id, target, Report::Completed));
    partial = choice(doc, Mode::PartialEdit, Path::CodexDirect, Scope::Mask);
    partial.context.references = {reference};
    CHECK(e.configure(partial));
    id = approved(e, doc);
    auto changed = e.dispatch(id, doc);
    CHECK(changed && changed->planes[0].alpha == request->planes[0].alpha);
    CHECK(changed->planes[1].alpha == request->planes[1].alpha);
    CHECK(e.report(id, doc.target(), Report::Completed));
    dab(doc, 3, 1, 56000);
    CHECK(!e.prepare(doc));
    partial.target = doc.target();
    CHECK(e.configure(partial));
    id = approved(e, doc);
    changed = e.dispatch(id, doc);
    CHECK(changed && changed->planes[0].alpha[2] > request->planes[0].alpha[2]);
    CHECK(request->planes[0].alpha[2] == 16000 && frozen->text == prompt);
    CHECK(e.report(id, doc.target(), Report::Completed));

    for (const auto ref : {LayerId{}, selected, hidden, LayerId{500}}) {
        partial.context.references = {ref};
        CHECK(!e.configure(partial) || !e.prepare(doc));
    }
    partial.context.references = {reference, reference};
    CHECK(!e.configure(partial));
    CHECK(doc.set_opacity(doc.target(), 0) == Verdict::Ready);
    CHECK(e.configure(choice(doc)) && !e.prepare(doc));
    CHECK(doc.set_opacity(doc.target(), 65535) == Verdict::Ready);
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    CHECK(e.configure(choice(doc, Mode::Redline)) && !e.prepare(doc));
    CHECK(e.configure(choice(doc)) && e.prepare(doc)); // read-only consultation
}

void context_limits() {
    core::Document doc(6, 7, 5);
    PromptEditor e;
    draft(e, doc);
    auto o = choice(doc, Mode::PartialEdit, Path::CodexDirect, Scope::Rectangle);
    constexpr auto high = std::numeric_limits<int>::max();
    constexpr auto low = std::numeric_limits<int>::min();
    for (Bounds b : {Bounds{}, Bounds{2, 2, 1, 3}, Bounds{0, -1, 3, 2}, Bounds{0, 0, 8, 5},
                     Bounds{0, 0, 7, 6}, Bounds{low, low, high, high}, Bounds{0, 0, high, high}}) {
        o.context.region = b;
        CHECK(!e.configure(o) || !e.prepare(doc));
    }
    o.context.region = {5, 4, 7, 5};
    CHECK(e.configure(o) && e.prepare(doc));
    o.context.mask = {255, 0};
    CHECK(!e.configure(o));
    o.context.scope = Scope::Mask;
    CHECK(e.configure(o) && e.prepare(doc));
    for (std::size_t n = 0; n <= 3; ++n) {
        o.context.mask.assign(n, n == 2 ? 0 : 255);
        CHECK(!e.configure(o) && !e.prepare(doc));
    }
    for (const auto scope : {Scope::TextOnly, Scope::SelectedLayer}) {
        o = choice(doc, Mode::Consult, Path::CodexDirect, scope);
        o.context.region = {0, 0, 1, 1};
        CHECK(!e.configure(o));
        o.context.region = {};
        o.context.mask = {255};
        CHECK(!e.configure(o));
    }
    core::Document large(7, 4096, 4096);
    const auto base = large.target().layer;
    CHECK(large.create_layer(large.target()) == Verdict::Ready);
    o = choice(large);
    CHECK(e.configure(o) && e.prepare(large));
    o.context.references = {base};
    CHECK(e.configure(o) && !e.prepare(large));
    o.context.scope = Scope::Rectangle;
    o.context.region = {0, 0, 4096, 2048};
    CHECK(e.configure(o) && e.prepare(large));
    ++o.context.region.bottom;
    CHECK(e.configure(o) && !e.prepare(large));
}

void incremental_snapshot() {
    core::Document doc(12, 7, 5);
    const auto ref = doc.target().layer;
    dab(doc, 1, 1, 46000);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    dab(doc, 3, 2, 25000);
    PromptEditor e;
    draft(e, doc);
    auto o = choice(doc, Mode::PartialEdit, Path::CodexDirect, Scope::Mask);
    o.context.references = {ref};
    CHECK(e.configure(o));
    auto id = approved(e, doc);
    const auto baseline = e.dispatch(id, doc);
    CHECK(baseline && e.report(id, doc.target(), Report::Completed));
    for (std::size_t n = 1; n <= 12; ++n) {
        id = approved(e, doc);
        CHECK(!e.dispatch_step(id, doc, 0) && e.phase() == Phase::Approved);
        for (std::size_t end = n; end < 12; end += n) {
            CHECK(!e.dispatch_step(id, doc, n) && e.phase() == Phase::Collecting);
            CHECK(!e.dispatch(id + 1, doc) && !e.report(id, doc.target(), Report::Completed));
        }
        auto snapshot = e.dispatch_step(id, doc, n);
        CHECK(snapshot && snapshot->planes.size() == 2 && !e.dispatch(id, doc));
        for (std::size_t i = 0; i < 2; ++i) {
            CHECK(snapshot->planes[i].layer == baseline->planes[i].layer);
            CHECK(snapshot->planes[i].alpha == baseline->planes[i].alpha);
        }
        CHECK(e.report(id, doc.target(), Report::Completed));
    }
    for (int stop = 0; stop < 5; ++stop) {
        id = approved(e, doc);
        CHECK(!e.dispatch_step(id, doc, 11) && e.phase() == Phase::Collecting);
        if (stop == 0) CHECK(e.cancel(id) && e.phase() == Phase::Cancelled);
        if (stop == 1) CHECK(!e.approve(id, {}));
        if (stop == 2) CHECK(e.insert("空"));
        if (stop == 3) {
            CHECK(doc.ink(doc.target(), {Event::Begin, 2, {2, 2, 0, true}}).verdict == Verdict::Ready);
            CHECK(!e.dispatch_step(id, doc, 1));
            CHECK(doc.ink(doc.target(), {Event::Cancel, 2, {}}).verdict == Verdict::Ready);
        }
        if (stop == 4) dab(doc, 3, 2, 31000);
        CHECK(!e.dispatch(id, doc) && !e.approve(id, quota));
    }
}

void revoke_and_recheck() {
    core::Document doc(8, 7, 5), other(9, 7, 5);
    PromptEditor e, peer;
    draft(e, doc);
    draft(peer, doc);
    const auto foreign = approved(peer, doc);
    auto old = approved(e, doc);
    CHECK(foreign != old && !e.dispatch(foreign, doc) && !peer.cancel(old));
    CHECK(e.cancel(old) && !e.dispatch(old, doc) && !e.approve(old, quota));
    const auto fresh = e.retry(old, doc);
    CHECK(fresh && fresh != old && !e.dispatch(fresh, doc));
    CHECK(!e.approve(old, quota) && e.approve(fresh, quota));
    CHECK(e.insert("。") && e.backspace() && e.text() == prompt);
    CHECK(!e.dispatch(fresh, doc) && !e.review());
    old = approved(e, doc);
    CHECK(!e.approve(old, {}) && !e.dispatch(old, doc) && !e.approve(old, quota));
    old = approved(e, doc);
    CHECK(!e.approve(old, {true, Usage::NoCharge}) && !e.dispatch(old, doc));
    for (int change = 0; change < 6; ++change) {
        CHECK(e.configure(choice(doc)));
        old = approved(e, doc);
        auto o = e.options();
        if (change == 0) o.mode = Mode::Redline;
        if (change == 1) o.context.scope = Scope::TextOnly;
        if (change == 2) o.effort = "small";
        if (change == 3) o.target = other.target();
        if (change == 4) o = choice(doc, Mode::FullRedraw, Path::GptImage);
        if (change == 5) o.model = "absent";
        CHECK(e.configure(o) == (change != 5));
        CHECK(!e.dispatch(old, doc) && !e.approve(old, quota) && !e.review());
    }
    CHECK(e.configure(choice(doc)));
    old = approved(e, doc);
    CHECK(e.set_catalog(e.catalog()) && !e.dispatch(old, doc) && !e.prepare(doc));
    CHECK(e.configure(choice(doc)));
    old = approved(e, doc);
    CHECK(!e.dispatch(old, other) && !e.dispatch(old, doc));
    old = approved(e, doc);
    dab(doc, 3, 3, 12000);
    CHECK(!e.dispatch(old, doc) && !e.prepare(doc));
    CHECK(doc.undo(doc.target()).committed && !e.prepare(doc));
    CHECK(!peer.dispatch(foreign, doc));
}

void cancellation_and_retry() {
    core::Document doc(10, 8, 5);
    const auto target = doc.target();
    PromptEditor e;
    draft(e, doc);
    CHECK(e.configure(choice(doc, Mode::Collaborate)));
    const auto id = approved(e, doc);
    CHECK(e.dispatch(id, doc) && !e.prepare(doc) && !e.percent());
    CHECK(!e.progress(id, -1) && !e.progress(id, 101) && !e.progress(id + 1, 5));
    CHECK(e.progress(id, 0) && e.progress(id, 37) && !e.progress(id, 36));
    CHECK(!e.report(id, {}, Report::Failed) && !e.report(id, target, Report::Stopped));
    CHECK(e.pause(id) && !e.progress(id, 50) && !e.report(id, target, Report::Completed));
    CHECK(e.resume(id) && e.report(id, target, Report::Interrupted));
    CHECK(!e.resume(id) && !e.progress(id, 60) && !e.retry(id, doc) && !e.prepare(doc));
    CHECK(e.report(id, target, Report::StillRunning) && e.progress(id, 80));
    CHECK(e.report(id, target, Report::Interrupted) && e.cancel(id));
    CHECK(e.phase() == Phase::Cancelling && !e.cancel(id) && e.percent() == 80);
    CHECK(!e.prepare(doc) && !e.retry(id, doc) && !e.progress(id, 90));
    CHECK(!e.report(id, target, Report::Completed) && !e.report(id, target, Report::StillRunning));
    CHECK(!e.report(id + 1, target, Report::Stopped) && e.report(id, target, Report::Stopped));
    CHECK(e.phase() == Phase::Cancelled && !e.report(id, target, Report::Completed));
    const auto next = e.retry(id, doc);
    CHECK(next > id && e.phase() == Phase::Reviewing && !e.percent() && !e.retry(id, doc));
    CHECK(!e.dispatch(next, doc) && !e.cancel(id) && e.approve(next, quota));
    CHECK(e.dispatch(next, doc) && !e.report(id, target, Report::Stopped));
    CHECK(e.report(next, target, Report::Failed) && !e.report(next, target, Report::Completed));
    const auto last = e.retry(next, doc);
    CHECK(last > next && e.review()->text == prompt && !e.dispatch(last, doc));
    CHECK(e.approve(last, quota) && e.dispatch(last, doc));
    CHECK(e.progress(last, 100) && e.phase() == Phase::Running);
    CHECK(e.report(last, target, Report::Completed) && !e.report(last, target, Report::Failed));
    CHECK(!e.retry(last, doc) && !e.cancel(last) && !e.dispatch(last, doc));
    CHECK(doc.target() == target && !doc.undo_depth() && !doc.redo_depth());

    const auto edited = approved(e, doc);
    CHECK(e.dispatch(edited, doc) && e.set_text("次の一筆"));
    CHECK(e.report(edited, target, Report::Failed));
    CHECK(!e.retry(edited, doc) && e.review()->text == prompt);
    CHECK(e.prepare(doc) && e.review()->text == "次の一筆");
}

void ink_priority() {
    integration::Session s(11, 17, 9);
    const auto& doc = s.document();
    const auto target = doc.target();
    const auto focus = s.workspace().focus();
    PromptEditor e;
    draft(e, doc);
    const auto old = approved(e, doc);
    const auto ink = [&](Event event, std::uint16_t pressure) {
        return s.mapped_ink({event, 4, {8, 4, pressure, event != Event::End}}, {1});
    };
    CHECK(ink(Event::Begin, 0).verdict == Verdict::Ready && doc.drawing());
    CHECK(!e.dispatch(old, doc) && !e.prepare(doc));
    CHECK(ink(Event::Cancel, 0).verdict == Verdict::Ready && !e.dispatch(old, doc));
    const auto sent = approved(e, doc);
    CHECK(e.dispatch(sent, doc) && !e.pause(sent));
    CHECK(ink(Event::Begin, 0).verdict == Verdict::Ready && e.progress(sent, 15));
    CHECK(ink(Event::Move, 42000).verdict == Verdict::Ready);
    CHECK(ink(Event::Move, 0).verdict == Verdict::Ready && e.cancel(sent));
    CHECK(e.report(sent, target, Report::Stopped) && !e.report(sent, target, Report::Completed));
    CHECK(doc.drawing() && doc.target() == target && !doc.undo_depth() && !doc.redo_depth());
    CHECK(s.workspace().focus() == focus && s.workspace().owner() == 4);
    CHECK(doc.layers().canvas(target.layer).alpha(8, 4) == 42000);
    CHECK(ink(Event::End, 0).committed && doc.undo_depth() == 1);
    CHECK(s.undo().committed && doc.redo_depth() == 1 && !e.retry(sent, doc));
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 17; ++x)
            CHECK(doc.layers().canvas(target.layer).alpha(x, y) == 0);
}

constexpr DraftRoute direct{Workflow::Direct, Path::CodexDirect};
constexpr DraftRoute generated{Workflow::Generated, Path::GptImage};
constexpr DraftRoute mixed{Workflow::Mixed, Path::GptImage};
// Intentionally differ from the discovery order, as a real host may do.
constexpr DraftRoute available[] = {
    mixed, {Workflow::Generated, Path::ComfyUI}, direct,
    {Workflow::Mixed, Path::ComfyUI}, generated
};

void same_draft(const Draft& a, const Draft& b) {
    CHECK(a.fields == b.fields && a.text == b.text);
    const auto& x = a.context;
    const auto& y = b.context;
    CHECK(x.scope == y.scope && x.mask == y.mask && x.references == y.references);
    CHECK(x.region.left == y.region.left && x.region.top == y.region.top &&
          x.region.right == y.region.right && x.region.bottom == y.region.bottom);
}

void rejected(const DraftResult& result, DraftError error) {
    CHECK(std::get<DraftError>(result) == error);
    CHECK(!draft_message(error).empty());
}

void draft_definition_and_replay() {
    const auto& op = draft_operation();
    CHECK(op.id == "aiprompt.draft" && op.version == 1 && op.invoke == validate_draft);
    CHECK(op.intents.size() == 2 && op.media.size() == 4 && op.modes.size() == 6 && op.routes.size() == 5);
    CHECK(op.scopes.size() == 4 && op.errors.size() == 15);
    auto unique = [](auto items) {
        std::set<std::string_view> ids, labels;
        for (const auto& item : items) {
            CHECK(!item.id.empty() && ids.insert(item.id).second);
            CHECK(!item.label.empty() && labels.insert(item.label).second);
        }
    };
    unique(op.parameters);
    unique(op.intents);
    unique(op.media);
    unique(op.modes);
    unique(op.routes);
    unique(op.scopes);
    unique(op.errors);
    unique(op.scope_parameters);
    CHECK(op.scope_parameters.size() == 4 && op.max_total_pixels == PromptEditor::max_pixels);
    CHECK(op.scope_parameters.back().max == PromptEditor::max_references);
    for (const auto& e : op.errors) CHECK(draft_message(e.value) == e.label);
    CHECK(op.parameters.size() == 11 && op.parameters[0].max == PromptEditor::max_text_bytes);
    for (const auto& p : op.parameters)
        CHECK(!p.type.empty() && !p.required_when.empty() && p.min <= p.max && p.omitted == "reject");
    const auto& replace = replacement_operation();
    CHECK(replace.id == "aiprompt.text.replace_utf16" && replace.version == 1);
    CHECK(replace.invoke == replace_utf16 && replace.parameters.size() == 5);
    unique(replace.parameters);
    NativeText sample{std::u16string(replace.example_text), replace.first, replace.last};
    CHECK(replace.invoke(sample, replace.example_insertion, replace.max_units));
    CHECK(sample == NativeText{u"青い鳥", 3, 3});
    CHECK(!op.native_win32);

    const DraftRoute only_direct[] = {direct};
    const DraftHost offline{nullptr, {}, only_direct, true};
    const Draft first = std::get<Draft>(op.invoke(offline, op.example, op.example_text));
    CHECK(first.text == op.example_text && first.fields.route == direct);
    CHECK(first.fields.intent == Intent::Blank && first.fields.target == Target{});
    CHECK(first.context.scope == Scope::TextOnly && first.context.references.empty());
    const DraftHost replay{nullptr, {}, available, true};
    same_draft(first, std::get<Draft>(validate_draft(replay, first.fields, first.text)));

    auto f = first.fields;
    f.route = mixed;
    const DraftRoute single_offers[] = {direct, generated};
    rejected(op.invoke({nullptr, {}, single_offers, true}, f, first.text), DraftError::Unavailable);
    rejected(op.invoke(offline, f, first.text), DraftError::Unavailable);
    f.route = direct;
    rejected(op.invoke({nullptr, {}, available, false}, f, first.text), DraftError::Unavailable);
    const DraftRoute duplicate[] = {direct, direct};
    rejected(op.invoke({nullptr, {}, duplicate, true}, f, first.text), DraftError::Unavailable);
    for (auto path : {Path::Unselected, Path::CodexDirect, Path::GptImage, Path::ComfyUI,
                      static_cast<Path>(-1)}) {
        for (auto plan : {Workflow::Unselected, Workflow::Direct, Workflow::Generated,
                          Workflow::Mixed, static_cast<Workflow>(-1)}) {
            f.route = {plan, path};
            const bool valid = (plan == Workflow::Direct && path == Path::CodexDirect) ||
                ((plan == Workflow::Generated || plan == Workflow::Mixed) &&
                 (path == Path::GptImage || path == Path::ComfyUI));
            if (!valid) rejected(op.invoke(replay, f, first.text), DraftError::InvalidRoute);
        }
    }
}

void draft_matrix() {
    const auto& op = draft_operation();
    core::Document doc(42, 9, 6);
    const auto target = doc.target();
    std::array<ScopeOffer, 4> choices{};
    for (std::size_t i = 0; i < choices.size(); ++i)
        choices[i] = {100 + i, target, choice(doc, Mode::Consult, Path::CodexDirect,
                                            op.scopes[i].value).context};
    DraftHost host{&doc, choices, available, true};
    // Scope bits: whole layer, text, rectangle, mask. Each row gives the
    // expected sets for direct, generated and explicitly mixed workflows.
    constexpr unsigned allowed[6][3] = {
        {15, 0, 0}, {13, 0, 0}, {12, 12, 12}, {1, 1, 1}, {13, 0, 0}, {0, 15, 0}
    };
    int current = 0, blank = 0;
    for (int m = 0; m < 6; ++m) {
        const auto mode = op.modes[static_cast<std::size_t>(m)].value;
        for (int r = 0; r < 5; ++r) {
            const auto route = available[r];
            const auto plan = route.workflow == Workflow::Direct ? 0 :
                route.workflow == Workflow::Generated ? 1 : 2;
            for (int t = 0; t < 4; ++t) {
                const auto& offer = choices[static_cast<std::size_t>(t)];
                const auto ok = (allowed[m][plan] & (1u << t)) != 0;
                const DraftFields fields{Intent::Existing, Medium::Comic, mode, route, target, offer.id};
                const auto typed = op.invoke(host, fields, "右端の木を\n少し細く");
                const auto form = read_draft_form(host, {1, m, r, t + 1, u"右端の木を\r\n少し細く", {}, {}});
                CHECK(op.supports(mode, route, fields.intent, offer.context.scope) == ok);
                if (!ok) {
                    rejected(typed, DraftError::Incompatible);
                    rejected(form, DraftError::Incompatible);
                    continue;
                }
                ++current;
                const auto& draft = std::get<Draft>(typed);
                CHECK(draft.fields == fields && draft.text == "右端の木を\n少し細く");
                same_draft(draft, std::get<Draft>(form));
                same_draft(draft, std::get<Draft>(op.invoke(host, draft.fields, draft.text)));
            }
            host.document = nullptr;
            for (int k = 0; k < 4; ++k) {
                const DraftFields fields{Intent::Blank, op.media[static_cast<std::size_t>(k)].value,
                                         mode, route, {}, 0, 93, 41};
                const bool ok = (m == 4 && plan != 1) || (m == 5 && plan == 1);
                const auto typed = validate_draft(host, fields, "灯台を描く");
                const auto form = read_draft_form(host, {k, m, r, 0, u"灯台を描く", u"93", u"41"});
                CHECK(op.supports(mode, route, fields.intent, Scope::TextOnly) == ok);
                if (!ok) {
                    rejected(typed, DraftError::Incompatible);
                    rejected(form, DraftError::Incompatible);
                    continue;
                }
                ++blank;
                const auto& d = std::get<Draft>(typed);
                CHECK(d.fields == fields && d.context.scope == Scope::TextOnly);
                CHECK(d.context.references.empty() && d.context.mask.empty() && d.context.region.empty());
                same_draft(d, std::get<Draft>(form));
            }
            host.document = &doc;
        }
    }
    CHECK(current == 33 && blank == 20);
    CHECK(doc.target() == target && !doc.undo_depth() && !doc.redo_depth());
}

void native_text_boundaries() {
    const DraftHost host{nullptr, {}, available, true};
    const auto& op = draft_operation();
    const auto make = [&](std::u16string_view text, bool composing = false) {
        return op.read_form(host, {0, 4, 2, 0, text, u"257", u"129", composing});
    };
    const NativeText original{u"ほ\u309a夏", 2, 3};
    const NativeText expected{u"ほ\u309a\r\n\U00020bb7", 6, 6};
    for (auto newline : {u"\n", u"\r", u"\r\n"}) {
        const auto insertion = std::u16string(newline) + u"\U00020bb7";
        for (std::size_t limit : {5u, 6u, 7u}) {
            auto edit = original;
            CHECK(replacement_operation().invoke(edit, insertion, limit) == (limit >= 6));
            CHECK(edit == (limit >= 6 ? expected : original));
        }
        const auto form = make(std::u16string(u"ほ\u309a") + insertion);
        const auto typed = op.invoke(host, op.example, "ほ\u309a\n\U00020bb7");
        same_draft(std::get<Draft>(form), std::get<Draft>(typed));
        CHECK(std::get<Draft>(form).text.size() == 11);
    }
    for (std::size_t i = 0; i <= 6; ++i) {
        auto edit = expected;
        edit.first = edit.last = i;
        const auto prior = edit;
        const bool valid = i == 0 || i == 2 || i == 4 || i == 6;
        CHECK(replace_utf16(edit, u"花") == valid);
        CHECK(valid || edit == prior);
    }
    auto edit = expected;
    edit.first = 6;
    edit.last = 2;
    CHECK(replace_utf16(edit, u"夏") && edit == NativeText{original.text, 3, 3});
    edit.last = std::numeric_limits<std::size_t>::max();
    CHECK(!replace_utf16(edit, u"朝"));
    edit = {u"\r\n海\r舟\n\U00020001秋", 8, 6};
    CHECK(replace_utf16(edit, u"灯り") && edit == NativeText{u"\r\n海\r\n舟\r\n灯り秋", 10, 10});
    CHECK(replace_utf16(edit, {}) && edit.first == 10);
    const auto invalid = [&](char16_t bad) {
        const std::u16string insertion{u'春', bad, u'秋'};
        auto field = original;
        CHECK(!replace_utf16(field, insertion) && field == original);
        rejected(make(insertion), DraftError::InvalidText);
        field = {insertion, 0, insertion.size()};
        const auto before = field;
        CHECK(!replace_utf16(field, u"冬") && field == before);
    };
    for (unsigned cp = 0xd800; cp <= 0xdfff; ++cp) invalid(static_cast<char16_t>(cp));
    for (char16_t c : {u'\0', u'\t', u'\x1f', u'\x7f', u'\x80', u'\x9f', u'\u202e', u'\ufeff'})
        invalid(c);
    for (auto value : {u"", u"　\r\n", u"\u200b"}) rejected(make(value), DraftError::EmptyText);
    auto top = make(u"\U0010ffff");
    CHECK(std::get<Draft>(top).text == "\xf4\x8f\xbf\xbf");
    rejected(make(u"あ", true), DraftError::Composing);
    rejected(make(u"あ\r\n", true), DraftError::Composing);
    CHECK(std::get<Draft>(make(u"朝")).text == "朝");
    CHECK(std::get<Draft>(make(u"朝\r\n")).text == "朝\n");
    constexpr auto n = PromptEditor::max_text_bytes;
    std::u16string full = u"朝";
    for (std::size_t i = 3; i < n; ++i) full += u"\r\n";
    const auto result = make(full);
    CHECK(std::get<Draft>(result).text == "朝" + std::string(n - 3, '\n'));
    rejected(make(full + u"x"), DraftError::InvalidText);
    rejected(make(std::u16string(2 * n + 1, u'x')), DraftError::InvalidText);
    edit = {full, 0, 1};
    CHECK(!replace_utf16(edit, u"\U00020001") && edit == NativeText{full, 0, 1});
    CHECK(replace_utf16(edit, u"夜") && edit.text.starts_with(u"夜\r\n"));
    for (auto bad : {"\x80", "\xc0\x80", "\xe3\x81", "\xed\xa0\x80", "\xf4\x90\x80\x80"})
        rejected(validate_draft(host, op.example, bad), DraftError::InvalidText);
}

void draft_failures() {
    const auto& op = draft_operation();
    core::Document doc(214, 6, 4);
    auto option = choice(doc, Mode::PartialEdit, Path::CodexDirect, Scope::Mask);
    ScopeOffer scope{9, doc.target(), option.context};
    const DraftHost host{&doc, {&scope, 1}, available, true};
    auto run = [&](const DraftFields& fields) { return op.invoke(host, fields, "夕焼け"); };
    for (auto v : {std::numeric_limits<int>::min(), -1, 0, 1, 32768, 32769,
                   std::numeric_limits<int>::max()}) {
        auto f = op.example;
        f.width = v;
        CHECK(std::holds_alternative<Draft>(run(f)) == (v == 1 || v == 32768));
        f.width = 1;
        f.height = v;
        CHECK(std::holds_alternative<Draft>(run(f)) == (v == 1 || v == 32768));
    }
    for (const auto* n : {u"", u"0", u"-1", u"12 ", u"３", u"32769", u"9.0", u"999999999999"}) {
        rejected(read_draft_form(host, {0, 4, 2, 0, u"月", n, u"4"}), DraftError::InvalidExtent);
        rejected(read_draft_form(host, {0, 4, 2, 0, u"月", u"4", n}), DraftError::InvalidExtent);
    }
    for (int n : {std::numeric_limits<int>::min(), -1, std::numeric_limits<int>::max()}) {
        rejected(read_draft_form(host, {n, 2, 2, 1, u"月", {}, {}}), DraftError::InvalidMedium);
        rejected(read_draft_form(host, {0, n, 2, 1, u"月", {}, {}}), DraftError::InvalidMode);
        rejected(read_draft_form(host, {0, 2, n, 1, u"月", {}, {}}), DraftError::InvalidRoute);
        rejected(read_draft_form(host, {0, 2, 2, n, u"月", {}, {}}), DraftError::InvalidTarget);
    }
    rejected(read_draft_form(host, {0, 2, 2, 1, u"月", u"1", {}}), DraftError::InvalidTarget);
    auto f = op.example;
    f.medium = Medium::Unselected;
    rejected(run(f), DraftError::InvalidMedium);
    f.medium = Medium::Comic;
    f.mode.reset();
    rejected(run(f), DraftError::InvalidMode);
    f.mode = static_cast<Mode>(-1);
    rejected(run(f), DraftError::InvalidMode);
    f = op.example;
    f.intent = Intent::Unselected;
    rejected(run(f), DraftError::InvalidTarget);
    f.intent = static_cast<Intent>(-1);
    rejected(run(f), DraftError::InvalidTarget);
    f = op.example;
    f.scope_id = scope.id;
    rejected(run(f), DraftError::InvalidTarget);
    f.scope_id = 0;
    f.target = doc.target();
    rejected(run(f), DraftError::InvalidTarget);
    f.intent = Intent::Existing;
    f.scope_id = scope.id;
    rejected(run(f), DraftError::InvalidTarget);
    f = {Intent::Existing, Medium::Comic, Mode::PartialEdit, mixed, doc.target(), scope.id};
    CHECK(std::holds_alternative<Draft>(run(f)));
    ScopeOffer duplicate[]{scope, scope};
    rejected(op.invoke({&doc, duplicate, available}, f, "月"), DraftError::InvalidScope);
    rejected(op.invoke({nullptr, host.scopes, available}, f, "月"), DraftError::InvalidTarget);
    for (int i = 0; i < 3; ++i) {
        auto stale = f;
        if (i == 0) ++stale.target.document;
        if (i == 1) ++stale.target.revision;
        if (i == 2) ++stale.target.layer;
        rejected(run(stale), DraftError::Stale);
        scope.target = stale.target;
        rejected(run(stale), DraftError::Stale);
        scope.target = f.target;
    }
    ++scope.id;
    rejected(run(f), DraftError::Unavailable);
    --scope.id;
    for (int i = 0; i < 7; ++i) {
        auto& c = scope.context;
        if (i == 0) c.mask.clear();
        if (i == 1) c.mask.assign(6, 0);
        if (i == 2) c.region = {4, 1, 7, 3};
        if (i == 3) c.references = {999};
        if (i == 4) c.references = {doc.target().layer};
        if (i == 5) c.scope = static_cast<Scope>(-1);
        if (i == 6) c.scope = Scope::TextOnly;
        rejected(run(f), DraftError::InvalidScope);
        scope.context = option.context;
    }
    const auto old = doc.target();
    CHECK(doc.ink(old, {Event::Begin, 8, {1, 1, 0, true}}).verdict == Verdict::Ready);
    rejected(run(f), DraftError::Busy);
    CHECK(doc.drawing() && doc.target() == old);
    CHECK(doc.ink(old, {Event::Cancel, 8, {}}).verdict == Verdict::Ready);
    CHECK(std::holds_alternative<Draft>(run(f)));
    CHECK(doc.set_locked(old, true) == Verdict::Ready);
    rejected(run(f), DraftError::Stale);
    scope.target = f.target = doc.target();
    rejected(run(f), DraftError::InvalidScope);
    CHECK(!doc.undo_depth() && !doc.redo_depth());
}

void sparse_mask_draft() {
    core::Document doc(912, 8193, 1);
    ScopeOffer offer{1, doc.target(), {Scope::Mask, {}, {}, {}}};
    const DraftHost host{&doc, {&offer, 1}, available};
    DraftFields f{Intent::Existing, Medium::PixelArt, Mode::PartialEdit, direct, doc.target(), 1};
    for (int width : {1, 4095, 4096, 4097, 8191, 8192, 8193}) {
        auto& mask = offer.context.mask;
        offer.context.region = {0, 0, width, 1};
        mask.assign(static_cast<std::size_t>(width), 0);
        f.scope_id = ++offer.id;
        rejected(validate_draft(host, f, "星"), DraftError::InvalidScope);
        for (const auto pos : {0, width / 2, width - 1}) {
            f.scope_id = ++offer.id;
            mask[static_cast<std::size_t>(pos)] = 1;
            auto accepted = validate_draft(host, f, "星");
            CHECK(std::get<Draft>(accepted).context.mask == mask);
            mask[static_cast<std::size_t>(pos)] = 0;
            CHECK(std::get<Draft>(accepted).context.mask[static_cast<std::size_t>(pos)] == 1);
        }
    }
}

// Host binding for one existing-document route. A creation or mixed draft
// must never lose its intent by being coerced into the single-path editor.
RequestId prepare_direct(PromptEditor& editor, const Draft& draft, const core::Document& doc) {
    const auto& f = draft.fields;
    if (f.intent != Intent::Existing || !f.mode || f.route != direct) return 0;
    Options options{f.target, *f.mode, f.route.path, "line", "small", {}, draft.context};
    if (!editor.set_catalog(offers()) || !editor.set_text(draft.text) || !editor.configure(options))
        return 0;
    return editor.prepare(doc);
}

void comic_reference_parity() {
    core::Document doc(std::numeric_limits<std::uint64_t>::max(), 7, 18);
    const auto markup = doc.target().layer;
    dab(doc, 3, 9, 65535);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto unused = doc.target().layer;
    dab(doc, 3, 9, 46000);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    dab(doc, 3, 9, 23000);
    const auto before = doc.target();
    const auto undo = doc.undo_depth();
    const Context area{Scope::Rectangle, {2, 8, 5, 10}, {}, {}};
    ScopeOffer choices[] = {{101, before, area}, {102, before, area}};
    choices[1].context.references = {markup};
    const DraftHost host{&doc, choices, available, true};
    constexpr auto text = "帽子のつばを短く。\n髪の線を保つ。";
    std::shared_ptr<const Request> plain;
    for (int i : {0, 1}) {
        const DraftFields fields{Intent::Existing, Medium::Comic, Mode::PartialEdit,
                                 direct, before, choices[i].id};
        const auto input = read_draft_form(host, {1, 2, 2, i + 1, u"帽子のつばを短く。\r髪の線を保つ。", {}, {}});
        const auto result = validate_draft(host, fields, text);
        const auto& draft = std::get<Draft>(result);
        same_draft(draft, std::get<Draft>(input));
        CHECK(draft.context.references == choices[i].context.references);
        PromptEditor editor;
        const auto id = prepare_direct(editor, draft, doc);
        CHECK(id && editor.phase() == Phase::Reviewing && !editor.dispatch(id, doc));
        CHECK(editor.approve(id, quota));
        auto payload = editor.dispatch(id, doc); // In memory only.
        CHECK(payload && payload->review->text == text && !editor.dispatch(id, doc));
        CHECK(payload->planes.size() == static_cast<std::size_t>(1 + i));
        CHECK(payload->planes[0].layer == before.layer && payload->planes[0].alpha[4] == 23000);
        if (!i) {
            plain = payload;
        } else {
            CHECK(payload->planes[0].alpha == plain->planes[0].alpha);
            CHECK(payload->planes[1].layer == markup && payload->planes[1].alpha[4] == 65535);
            choices[1].context.references[0] = unused;
            choices[1].id = 103;
            CHECK(draft.context.references == std::vector<LayerId>{markup});
            rejected(validate_draft(host, fields, text), DraftError::Unavailable);
        }
        CHECK(editor.report(id, before, Report::Completed));
    }
    CHECK(doc.target() == before && doc.undo_depth() == undo && !doc.redo_depth());
    CHECK(doc.layers().canvas(markup).alpha(3, 9) == 65535);
    CHECK(doc.layers().canvas(unused).alpha(3, 9) == 46000);
    CHECK(doc.select_layer(before, markup) == Verdict::Ready);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    CHECK(doc.select_layer(doc.target(), before.layer) == Verdict::Ready);
    choices[1] = {104, doc.target(), area};
    choices[1].context.references = {markup};
    const DraftFields hidden{Intent::Existing, Medium::Comic, Mode::PartialEdit,
                             direct, doc.target(), 104};
    rejected(validate_draft(host, hidden, text), DraftError::InvalidScope);

    PromptEditor editor;
    const auto& op = draft_operation();
    CHECK(!prepare_direct(editor, std::get<Draft>(op.invoke(host, op.example, text)), doc));
    auto both = op.example;
    both.route = mixed;
    CHECK(!prepare_direct(editor, std::get<Draft>(op.invoke(host, both, text)), doc));
    CHECK(editor.phase() == Phase::Draft && !editor.review());
}

void editor_registry_replay() {
    using E = PromptEditor;
    const auto operations = editor_operations();
    std::set<std::string_view> ids;
    for (const auto& op : operations) {
        CHECK(op.id.starts_with("aiprompt.") && ids.insert(op.id).second);
        CHECK(op.version == 1 && !op.purpose.empty());
        for (const auto& p : op.parameters) CHECK(!p.id.empty() && !p.type.empty() && p.min <= p.max);
    }
    CHECK(ids.size() == 29 && !ids.contains(draft_operation().id) && !ids.contains(replacement_operation().id));
    core::Document doc(501, 6, 3);
    const auto before = doc.target();
    std::shared_ptr<const Request> first;
    for (int pass : {0, 1}) {
        E e;
        auto remaining = ids;
        auto call = [&]<class Method, class... Args>(std::string_view id, Method expected,
                                                     Args&&... args) -> decltype(auto) {
            for (const auto& op : operations) {
                if (op.id != id) continue;
                const auto* fn = std::get_if<Method>(&op.method);
                CHECK(fn && *fn == expected && op.parameters.size() == sizeof...(args));
                remaining.erase(id);
                return (e.*(*fn))(std::forward<Args>(args)...);
            }
            throw std::runtime_error("missing editor operation");
        };
        CHECK(call("aiprompt.set_text", &E::set_text, "山夕雲"));
        CHECK(call("aiprompt.select", &E::select, std::size_t{3}, std::size_t{6}));
        CHECK(call("aiprompt.selection", &E::selection) == Selection{3, 6});
        CHECK(call("aiprompt.insert", &E::insert, "朝"));
        CHECK(call("aiprompt.erase_forward", &E::erase_forward));
        CHECK(call("aiprompt.backspace", &E::backspace));
        CHECK(call("aiprompt.move", &E::move, Move::Home, false));
        CHECK(call("aiprompt.begin_composition", &E::begin_composition));
        CHECK(call("aiprompt.composing", &E::composing));
        CHECK(call("aiprompt.cancel_composition", &E::cancel_composition));
        CHECK(call("aiprompt.begin_composition", &E::begin_composition));
        CHECK(call("aiprompt.commit_composition", &E::commit_composition, "遠くの\r\n"));
        CHECK(call("aiprompt.text", &E::text) == "遠くの\n山");
        CHECK(call("aiprompt.set_catalog", &E::set_catalog, offers()));
        CHECK(call("aiprompt.catalog", &E::catalog).revision == 7);
        CHECK(call("aiprompt.configure", &E::configure, choice(doc, Mode::Collaborate)));
        CHECK(call("aiprompt.options", &E::options).target == before);
        const auto cancelled = call("aiprompt.prepare", &E::prepare, doc);
        CHECK(cancelled && call("aiprompt.review", &E::review)->id == cancelled);
        CHECK(call("aiprompt.cancel", &E::cancel, cancelled));
        const auto id = call("aiprompt.retry", &E::retry, cancelled, doc);
        CHECK(id > cancelled && !call("aiprompt.dispatch", &E::dispatch, id, doc));
        CHECK(call("aiprompt.approve", &E::approve, id, quota));
        CHECK(!call("aiprompt.dispatch_step", &E::dispatch_step, id, doc, std::size_t{1}));
        CHECK(call("aiprompt.phase", &E::phase) == Phase::Collecting);
        const auto request = call("aiprompt.dispatch", &E::dispatch, id, doc);
        CHECK(request && request->planes.size() == 1 && request->review->text == "遠くの\n山");
        if (!pass) first = request;
        else {
            CHECK(request->review->id != first->review->id);
            CHECK(request->planes[0].alpha == first->planes[0].alpha);
            CHECK(request->review->options.target == first->review->options.target);
        }
        CHECK(call("aiprompt.progress", &E::progress, id, 43));
        CHECK(call("aiprompt.percent", &E::percent) == 43);
        CHECK(call("aiprompt.pause", &E::pause, id));
        CHECK(call("aiprompt.resume", &E::resume, id));
        CHECK(call("aiprompt.report", &E::report, id, before, Report::Completed));
        CHECK(remaining.empty() && doc.target() == before && !doc.undo_depth() && !doc.redo_depth());
    }
}



} // namespace

int main(int argc, char** argv) {
    (void)argv;
    CHECK(argc == 1);
    edit_multiline();
    reject_bad_text();
    paths_and_scopes();
    destination_and_model();
    selective_planes();
    context_limits();
    incremental_snapshot();
    revoke_and_recheck();
    cancellation_and_retry();
    ink_priority();
    draft_definition_and_replay();
    draft_matrix();
    native_text_boundaries();
    draft_failures();
    sparse_mask_draft();
    comic_reference_parity();
    editor_registry_replay();
}
