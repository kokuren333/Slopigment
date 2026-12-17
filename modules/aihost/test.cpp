// SPDX-License-Identifier: Apache-2.0
#include "modules/aihost/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::aihost;
using integration::Consent;
using integration::Session;
using input::Action;

constexpr int width = 31, height = 15;
constexpr Bounds crop{4, 2, 25, 13};
constexpr auto high = std::numeric_limits<int>::max();
constexpr auto low = std::numeric_limits<int>::min();
constexpr std::array clients{Client::Gui, Client::Cli, Client::Mcp};
constexpr std::array modes{Mode::Consult, Mode::RedPen, Mode::Partial, Mode::Redraw,
                           Mode::Collaborate, Mode::Generate};
const std::array<Route, 3> catalog{{
    {Method::Codex, "試験端末", "仮モデル甲", "弱", "利用枠 A", {}, {}, {}},
    {Method::GptImage, "試験先乙", "仮モデル乙", {}, "利用枠 B", {}, {{"精度", "中"}}, {}},
    {Method::ComfyUI, "試験先丙", "仮モデル丙", {}, "利用枠 C", "試験工程 2",
     {{"段数", "4"}}, {{"入力", "処理"}, {"処理", "出力"}}}
}};

Draft draft(const Session& s, Mode mode, std::size_t route = 0, Client client = Client::Gui) {
    Draft d{client, mode, s.document().target(), "石畳の奥行きを残す。\n影の向きは？ 「&」と％も保持",
            catalog.at(route), {}, {}};
    if (mode == Mode::Partial) d.region = crop;
    return d;
}

Key start(Dispatcher& host, const Draft& d) {
    const auto key = host.prepare(d, catalog).value();
    CHECK(host.dispatch(key, Consent::Granted, catalog));
    return key;
}

Drawing marks() {
    return {{{Tool::Brush, {9, 7, 2, 38000}}, {Tool::Brush, {11, 7, 2, 28000}}}};
}

Replacement plane(int w = width, int h = height) {
    Replacement result{w, h, {}};
    for (int i = 0; i < w * h; ++i) {
        const auto v = static_cast<std::uint16_t>((i * 73 + 1) % 65536);
        result.pixels.push_back(i % 2 ? Pixel{v, 0, 15000, 12000} : Pixel{10, v, 300, 32768});
    }
    return result;
}

Reply response(Mode);

void dab(Session& s, int x, int y, std::uint16_t alpha = 23000) {
    CHECK(s.mapped_ink({Event::Begin, 3, {x, y, alpha, true}}, {1}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 3, {}}, {}).committed);
}

struct State {
    Target target;
    std::size_t undo, redo, bytes;
    std::vector<std::tuple<LayerId, bool, bool, std::uint16_t, std::size_t>> layers;
    std::vector<std::uint16_t> pixels;
    bool operator==(const State&) const = default;
};

State snapshot(const Session& s) {
    const auto& doc = s.document();
    const auto& layers = doc.layers();
    State state{doc.target(), doc.undo_depth(), doc.redo_depth(), doc.history_bytes(), {}, {}};
    for (std::size_t i = 0; i < layers.layer_count(); ++i) {
        const auto l = layers.layer_at(i);
        const auto* ink = l.id ? &layers.canvas(l.id) : nullptr;
        state.layers.emplace_back(l.id, l.visible, doc.locked(l.id), l.opacity,
                                  ink ? ink->tile_count() : 0);
        for (int y = 0; y < layers.height(); ++y)
            for (int x = 0; x < layers.width(); ++x)
                state.pixels.push_back(ink ? ink->alpha(x, y) : layers.sample_gray(x, y));
    }
    return state;
}

void routes_and_consent() {
    Session s(1, width, height);
    Dispatcher host(s);
    const auto initial = snapshot(s);
    int allowed = 0;
    Key previous;
    for (auto client : clients) for (auto mode : modes) for (std::size_t i = 0; i < 3; ++i) {
        auto d = draft(s, mode, i, client);
        const auto key = host.prepare(d, catalog);
        const bool expected = i == 0 ? mode != Mode::Generate
            : mode == Mode::Partial || mode == Mode::Redraw || mode == Mode::Generate;
        CHECK(bool(key) == expected);
        if (!key) continue;
        ++allowed;
        const auto original = d.prompt;
        d.prompt.clear();
        d.route.usage.clear();
        d.region = Bounds{};
        const auto* frozen = host.confirmation(*key);
        CHECK(frozen && frozen->prompt == original && frozen->route == catalog[i]);
        CHECK(frozen->target == initial.target && frozen->mode == mode && frozen->client == client);
        CHECK(!host.prepare(draft(s, Mode::Consult), catalog));
        CHECK(!host.dispatch(*key, Consent::None, catalog));
        CHECK(!host.dispatch(previous, Consent::Granted, catalog));
        auto disappeared = catalog;
        disappeared[i].usage = "変更後";
        CHECK(!host.dispatch(*key, Consent::Granted, disappeared));
        CHECK(host.phase() == Phase::Prepared && s.proposals().phase() == integration::Phase::Prepared);
        const auto out = host.dispatch(*key, Consent::Granted, catalog).value();
        CHECK(out.key == *key && out.confirmed.prompt == original && out.confirmed.route == catalog[i]);
        CHECK(out.alpha.size() == (mode == Mode::Consult ? 0u : mode == Mode::Partial ? 231u : 465u));
        CHECK(!host.dispatch(*key, Consent::Granted, catalog));
        // No response-type fallback. In particular, a generated crop may
        // only enter the Partial route which explicitly chose that method.
        const bool crop_image = mode == Mode::Partial && i != 0;
        Reply valid = crop_image ? Reply{plane(21, 11)} : response(mode);
        for (auto type : {Mode::Consult, Mode::RedPen, Mode::Partial, Mode::Generate}) {
            auto wrong = type == Mode::Generate && mode == Mode::Partial ? Reply{plane(21, 11)} : response(type);
            if (wrong.index() != valid.index()) CHECK(!host.receive(*key, std::move(wrong)));
        }
        CHECK(host.receive(*key, std::move(valid)));
        CHECK(host.review(*key, View::Proposal) && !host.receive(*key, response(mode)));
        CHECK(host.cancel(*key) && !host.confirmation(*key));
        previous = *key;
    }
    CHECK(allowed == 33 && snapshot(s) == initial);

    const auto invalid = [&](auto change) {
        auto d = draft(s, Mode::Partial);
        change(d);
        CHECK(!host.prepare(d, catalog));
    };
    invalid([](Draft& d) { d.client = static_cast<Client>(45); });
    invalid([](Draft& d) { d.mode = static_cast<Mode>(45); });
    invalid([](Draft& d) { d.route.method = Method::Unset; });
    invalid([](Draft& d) { d.route.effort = "未登録"; });
    invalid([](Draft& d) { d.route.destination = "別の端末"; });
    invalid([](Draft& d) { d.route.model = "別のモデル"; });
    invalid([](Draft& d) { d.route = catalog[2]; d.route.edges.clear(); });
    invalid([](Draft& d) { d.route = catalog[1]; d.route.parameters[0].second = "別"; });
    invalid([](Draft& d) { d.target.layer = 0; });
    invalid([](Draft& d) { ++d.target.document; });
    invalid([](Draft& d) { ++d.target.revision; });
    invalid([](Draft& d) { d.region.reset(); });
    invalid([](Draft& d) { d.mode = Mode::Redraw; });
    for (auto b : {Bounds{}, Bounds{low, 1, high, 9}, Bounds{0, 0, width + 1, 1}, Bounds{1, 0, 1, 3}})
        invalid([&](Draft& d) { d.region = b; });
    for (const auto& bad : {std::string{}, std::string("　 \t\n"), std::string("x\0y", 3),
                            std::string(8193, 'a'), std::string("\xf0\x90"), std::string("\xed\xa0\x80"),
                            std::string("\xc0\x80"), std::string("a\xe2\x80\xae")})
        invalid([&](Draft& d) { d.prompt = bad; });
    auto d = draft(s, Mode::Consult);
    d.route.usage.clear();
    CHECK(!host.prepare(d, std::span{&d.route, 1}));
    Session large(2, 32768, 32768);
    Dispatcher large_host(large);
    CHECK(!large_host.prepare(draft(large, Mode::Redraw), catalog));
}

void selected_only() {
    Session s(3, width, height);
    Dispatcher host(s);
    const auto& doc = s.document();
    const auto& layers = doc.layers();
    dab(s, 10, 7, 65535);
    const auto lower = doc.target().layer;
    CHECK(s.create_layer(doc.target()) == Verdict::Ready);
    dab(s, 6, 5, 31000);
    dab(s, 23, 11);
    auto d = draft(s, Mode::Redraw);
    auto key = host.prepare(d, catalog).value();
    auto out = host.dispatch(key, Consent::Granted, catalog).value();
    CHECK(out.alpha.size() == width * height && out.alpha[7 * width + 10] == 0);
    const auto& ink = layers.canvas(doc.target().layer);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x)
        CHECK(out.alpha.at(static_cast<std::size_t>(width * y + x)) == ink.alpha(x, y));
    CHECK(host.cancel(key));
    d.target.layer = lower;
    CHECK(!host.prepare(d, catalog));

    d = draft(s, Mode::Partial);
    d.mask.resize(231, 1);
    d.mask[65] = 0;
    key = host.prepare(d, catalog).value();
    d.mask[65] = 1;
    out = host.dispatch(key, Consent::Granted, catalog).value();
    CHECK(!out.confirmed.mask[65] && ink.alpha(6, 5) == 31000);
    std::size_t i = 0;
    for (int y = crop.top; y < crop.bottom; ++y) for (int x = crop.left; x < crop.right; ++x, ++i)
        CHECK(out.alpha.at(i) == (i == 65 ? 0 : ink.alpha(x, y)));
    CHECK(host.cancel(key));
    for (int choice = 0; choice < 3; ++choice) {
        const auto toggle = [&](bool enabled) {
            if (choice == 0) return s.set_visible(doc.target(), enabled);
            if (choice == 1) return s.set_opacity(doc.target(), enabled ? 65535 : 0);
            return s.set_locked(doc.target(), !enabled);
        };
        key = host.prepare(draft(s, Mode::RedPen), catalog).value();
        CHECK(toggle(false) == Verdict::Ready);
        CHECK(!host.dispatch(key, Consent::Granted, catalog) && host.cancel(key));
        CHECK(!host.prepare(draft(s, Mode::RedPen), catalog));
        auto question = draft(s, Mode::Consult);
        question.region = crop;
        CHECK(!host.prepare(question, catalog));
        key = start(host, draft(s, Mode::Consult));
        CHECK(host.cancel(key) && toggle(true) == Verdict::Ready);
    }
}

void consultation_and_red_pen() {
    for (auto client : clients) {
        Session s(4, width, height);
        Dispatcher host(s);
        dab(s, 10, 7, 65535);
        dab(s, 26, 10);
        CHECK(s.undo().committed);
        const auto before = snapshot(s);
        const integration::Advice answer{"反射光が強めです。\n明るい縁を少し細くすると奥行きが出ます。"};
        auto key = start(host, draft(s, Mode::Consult, 0, client));
        CHECK(!host.receive(key, marks()) && !host.receive(key, plane()));
        CHECK(!host.receive(key, integration::Advice{" "}));
        CHECK(host.receive(key, answer) && !host.receive(key, answer));
        const auto result = host.review(key, View::Proposal).value();
        CHECK(result.content == Content::Answer && result.pixels.empty() && result.text == answer.text);
        CHECK(!result.approval && !host.accept(result.approval).committed);
        CHECK(host.reject(key) && snapshot(s) == before);
        const RedPen pen{{{7, 7}, {13, 7}}, "この線を水平に。"};
        key = start(host, draft(s, Mode::RedPen, 0, client));
        for (auto bad : {RedPen{{{8, 3}}, "印"}, RedPen{{{8, 3}, {8, 3}}, "印"},
                         RedPen{{{low, 7}, {high, 7}}, "印"}, RedPen{pen.line, ""}})
            CHECK(!host.receive(key, std::move(bad)));
        CHECK(!host.receive(key, answer) && !host.receive(key, marks()));
        CHECK(host.receive(key, pen));
        const auto red = host.review(key, View::Proposal, false).value();
        CHECK(!red.approval && red.text.empty() && red.content == Content::RedPen);
        const auto annotated = host.review(key, View::Proposal, true).value();
        CHECK(annotated.pixels == red.pixels && annotated.text == pen.comment);
        CHECK(!host.accept(annotated.approval).committed);
        const auto original = host.review(key, View::Original).value();
        CHECK(original.text == pen.comment);
        const auto diff = host.review(key, View::Difference).value();
        const auto mono = host.review(key, View::MonochromeLine).value();
        CHECK(mono.approval && mono.text.empty() && snapshot(s) == before);
        std::size_t i = 0;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x, ++i) {
            const auto v = before.pixels[i];
            const Pixel paper{v, v, v};
            const bool on = (x >= 7 && x <= 13 && y >= 6 && y <= 8)
                          || ((x == 6 || x == 14) && y == 7);
            CHECK(original.pixels.at(i) == paper);
            CHECK(red.pixels.at(i) == (on ? Pixel{65535, 0, 0} : paper));
            CHECK(mono.pixels.at(i) == (on ? Pixel{} : paper));
            CHECK(diff.pixels.at(i) == (on ? Pixel{std::uint16_t(65535 - v), v, v} : Pixel{}));
        }
        const auto plain = host.review(key, View::Original, false).value();
        CHECK(plain.text.empty() && plain.pixels == original.pixels);
        CHECK(!host.accept(mono.approval).committed && host.reject(key) && snapshot(s) == before);
        CHECK(s.redo().committed && s.undo().committed);
        key = start(host, draft(s, Mode::RedPen, 0, client));
        CHECK(host.receive(key, pen));
        const auto fresh = host.review(key, View::MonochromeLine).value().approval;
        CHECK(fresh && !host.accept(mono.approval).committed);
        CHECK(host.accept(fresh).committed && s.document().redo_depth() == 0);
        CHECK(!host.accept(fresh).committed);
        const auto after = snapshot(s);
        for (i = 0; i < mono.pixels.size(); ++i) {
            CHECK(after.pixels.at(i) == mono.pixels[i].r);
            CHECK(after.pixels.at(i + 2 * width * height) == (red.pixels[i].r != red.pixels[i].g ? 65535 : 0));
        }
        CHECK(s.undo().committed && snapshot(s).pixels == before.pixels);
        CHECK(s.redo().committed && snapshot(s).pixels == after.pixels);
    }
}

void replacement_review() {
    Session s(5, width, height);
    Dispatcher host(s);
    dab(s, 5, 6, 65535);
    const auto before = snapshot(s);
    // A copied source with a single extra pixel must not pass as a redraw.
    // Different RGB hidden under zero alpha does not count as a second change.
    for (bool add_point : {false, true}) {
        const auto k = start(host, draft(s, Mode::Redraw));
        Replacement copy{width, height, {}};
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const auto a = s.document().layers().canvas(k.target.layer).alpha(x, y);
            copy.pixels.push_back({0, 0, 0, a});
        }
        copy.pixels[0] = {200, 12000, 9000, 0};
        if (add_point) copy.pixels[1].a = 65535;
        CHECK(host.receive(k, std::move(copy)));
        CHECK(!host.review(k, View::Proposal) && host.phase() == Phase::Failed);
        CHECK(!host.accept({k, 1}).committed && snapshot(s) == before);
    }
    for (const auto mode : {Mode::Redraw, Mode::Generate, Mode::Partial}) {
        for (std::size_t route = mode == Mode::Redraw ? 0u : 1u; route < 3; ++route) {
            auto d = draft(s, mode, route);
            const bool part = mode == Mode::Partial;
            if (part) {
                d.mask.assign(231, 1);
                d.mask[85] = 0; // document (5,6)
            }
            const auto key = start(host, d);
            auto input = plane(part ? 21 : width, part ? 11 : height);
            input.pixels[part ? 85 : 6 * width + 5] = {0, 0, 0, 0};
            CHECK(!host.receive(key, marks()));
            CHECK(!host.receive(key, Replacement{high, high, {}}));
            CHECK(!host.receive(key, Replacement{input.width, input.height, {Pixel{}}}));
            CHECK(!host.receive(key, Replacement{input.height, input.width, input.pixels}));
            CHECK(host.receive(key, input) && !host.receive(key, input));
            const auto a = host.review(key, View::Original).value();
            const auto b = host.review(key, View::Proposal).value();
            const auto diff = host.review(key, View::Difference).value();
            CHECK(!b.approval && b.content == Content::Replacement);
            CHECK(!host.accept(b.approval).committed && !host.review(key, View::MonochromeLine));
            std::size_t i = 0;
            for (int y = b.region.top; y < b.region.bottom; ++y)
                for (int x = b.region.left; x < b.region.right; ++x, ++i) {
                    const auto v = s.document().layers().canvas(key.target.layer).alpha(x, y);
                    const Pixel old{0, 0, 0, v};
                    const auto p = part && !d.mask.at(i) ? old : input.pixels.at(i);
                    CHECK(a.pixels.at(i) == old && b.pixels.at(i) == p);
                    CHECK(diff.pixels.at(i) == Pixel{p.r, p.g, p.b, std::uint16_t(std::abs(v - p.a))});
                }
            CHECK(i == input.pixels.size() && !host.accept({key, 1}).committed);
            CHECK(host.reject(key) && snapshot(s) == before);
        }
    }
}

void partial_and_history() {
    for (auto client : clients) {
        Session s(6, width, height);
        Dispatcher host(s);
        const auto& doc = s.document();
        const auto& layers = doc.layers();
        dab(s, 9, 7);
        const auto before = snapshot(s);
        auto d = draft(s, Mode::Partial, 0, client);
        for (auto m : {std::vector<std::uint8_t>(2, 1), std::vector<std::uint8_t>(231),
                       std::vector<std::uint8_t>(231, 2)}) {
            d.mask = std::move(m);
            CHECK(!host.prepare(d, catalog));
        }
        d.mask.assign(231, 1);
        d.mask[108] = 0; // (7,7) is covered by the first brush at (9,7)
        auto key = start(host, d);
        CHECK(!host.receive(key, marks()) && host.cancel(key));
        d.mask[108] = 1;
        d.mask[66] = 0; // (7,5) inside its bounding box, outside the disk
        key = start(host, d);
        for (auto bad : {core::Dab{4, 7, 1, 1}, core::Dab{24, 7, 1, 1}, core::Dab{7, 2, 1, 1},
                         core::Dab{7, 12, 1, 1}, core::Dab{9, 7, high, 1}, core::Dab{high, low, 1, 1},
                         core::Dab{9, 7, 0, 1}, core::Dab{9, 7, 1, 0}, core::Dab{9, 7, 1, 65536}}) {
            auto invalid = marks();
            invalid.operations.push_back({Tool::Brush, bad});
            CHECK(!host.receive(key, std::move(invalid)));
        }
        auto too_many = marks();
        too_many.operations.resize(257, too_many.operations.front());
        CHECK(!host.receive(key, std::move(too_many)));
        CHECK(!host.receive(key, plane(21, 11)) && !host.receive(key, Drawing{}));
        CHECK(host.receive(key, marks()) && !host.accept({key, 1}).committed);
        const auto review = host.review(key, View::Proposal).value();
        CHECK(review.approval && review.content == Content::Overlay);
        const auto diff = host.review(key, View::Difference).value();
        CHECK(!host.accept(review.approval).committed && snapshot(s) == before);
        CHECK(host.review(key, View::Original));
        const auto hidden = host.review(key, View::Proposal).value().approval;
        CHECK(host.hide_review(key) && !host.hide_review(key));
        CHECK(!host.accept(hidden).committed && host.phase() == Phase::Received);
        const auto shown = host.review(key, View::Proposal).value();
        CHECK(shown.pixels == review.pixels && shown.approval.review != review.approval.review);
        CHECK(!host.accept(review.approval).committed && !host.accept(hidden).committed);
        CHECK(snapshot(s) == before);
        CHECK(host.accept(shown.approval).committed && host.phase() == Phase::Applied);
        CHECK(!host.accept(shown.approval).committed && !host.receive(key, marks()));
        CHECK(doc.undo_depth() == before.undo + 1 && doc.target().revision == before.target.revision + 1);
        CHECK(doc.target().layer == before.target.layer && layers.layer_count() == 3);
        const auto top = layers.layer_at(2).id;
        const auto after = snapshot(s);
        Canvas expected(width, height);
        expected.dab({9, 7, 38000, true}, 2);
        expected.dab({11, 7, 28000, true}, 2);
        std::size_t i = 0, j = 0;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x, ++i) {
            CHECK(layers.canvas(before.target.layer).alpha(x, y) == before.pixels.at(width * height + i));
            CHECK(layers.canvas(top).alpha(x, y) == expected.alpha(x, y));
            if (x >= crop.left && x < crop.right && y >= crop.top && y < crop.bottom) {
                CHECK(review.pixels.at(j).r == after.pixels[i]);
                CHECK(diff.pixels.at(j).r == std::abs(before.pixels[i] - after.pixels[i]));
                ++j;
            } else CHECK(before.pixels[i] == after.pixels[i]);
        }
        CHECK(j == review.pixels.size());
        CHECK(s.undo().committed && snapshot(s).pixels == before.pixels && doc.undo_depth() == 1);
        CHECK(s.undo().committed && layers.canvas(before.target.layer).tile_count() == 0);
        CHECK(s.redo().committed && snapshot(s).pixels == before.pixels);
        CHECK(s.redo().committed && snapshot(s).pixels == after.pixels && layers.layer_at(2).id != top);
        const auto restored = layers.layer_at(2).id;
        CHECK(s.select_layer(doc.target(), restored) == Verdict::Ready);
        dab(s, 22, 10);
        const auto touched = snapshot(s);
        CHECK(s.undo().committed && snapshot(s).pixels == after.pixels);
        CHECK(s.undo().committed && snapshot(s).pixels == before.pixels);
        CHECK(s.redo().committed && layers.layer_at(2).id != restored);
        CHECK(s.redo().committed && snapshot(s).pixels == touched.pixels);
    }
}

// All nonempty binary masks on a tiny canvas, including clipped disks. The
// oracle asks Canvas for the actual footprint, independent of the row scan.
void mask_oracle() {
    Session s(13, 3, 3);
    Dispatcher host(s);
    auto d = draft(s, Mode::Partial);
    d.region.reset();
    int checked = 0, accepted = 0;
    for (int radius : {1, 2}) for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) {
        Canvas oracle(3, 3);
        oracle.dab({x, y, 1, true}, radius);
        for (int bits = 1; bits < 512; ++bits) {
            bool fits = true;
            d.mask.clear();
            for (int i = 0; i < 9; ++i) {
                const bool allowed = (bits & (1 << i)) != 0;
                d.mask.push_back(allowed);
                if (!allowed && oracle.alpha(i % 3, i / 3)) fits = false;
            }
            const auto k = start(host, d);
            CHECK(host.receive(k, Drawing{{{Tool::Brush, {x, y, radius, 1}}}}) == fits);
            if (fits) {
                const auto r = host.review(k, View::Proposal).value();
                for (int i = 0; i < 9; ++i)
                    CHECK(r.pixels.at(static_cast<std::size_t>(i)).g == 65535 - oracle.alpha(i % 3, i / 3));
                ++accepted;
            }
            CHECK(host.cancel(k));
            ++checked;
        }
    }
    CHECK(checked == 9198 && accepted == 449 && s.document().undo_depth() == 0);
}

void limits_and_session_lifetime() {
    Session s(14, 1920, 1080);
    Key abandoned;
    {
        Dispatcher first(s);
        auto d = draft(s, Mode::RedPen);
        d.prompt = std::string(8188, 'a') + "𠮷";
        abandoned = start(first, d);
        CHECK(!first.receive(abandoned, RedPen{{{3, 6}, {259, 6}}, "長い線"}));
        CHECK(first.receive(abandoned, RedPen{{{3, 6}, {258, 6}}, "上限"}));
        Dispatcher rival(s);
        CHECK(!rival.prepare(d, catalog) && !rival.cancel(abandoned));
    }
    CHECK(s.proposals().phase() == integration::Phase::Cancelled);
    Dispatcher next(s);
    auto d = draft(s, Mode::Partial);
    d.region = Bounds{10, 30, 1035, 1055};
    d.mask.assign(1025 * 1025, 1);
    auto k = start(next, d);
    CHECK(!next.cancel(abandoned) && !next.receive(abandoned, marks()));
    CHECK(!next.receive(k, Drawing{{{Tool::Brush, {522, 542, 512, 1}}}}));
    CHECK(next.receive(k, Drawing{{{Tool::Brush, {522, 542, 511, 1}}}}));
    CHECK(next.reject(k));
    d.mask[512 * 1025 + 1023] = 0;
    k = start(next, d);
    CHECK(!next.receive(k, Drawing{{{Tool::Brush, {522, 542, 511, 1}}}}));
    CHECK(next.cancel(k));
}

Drawing collaboration() {
    return {{{Tool::NewLayer, {}}, {Tool::Brush, {5, 6, 1, 45000}},
             {Tool::Brush, {22, 6, 2, 17000}}, {Tool::Erase, {5, 6, 2, 65535}}}};
}

std::array<Key, 7> mismatches(Key k) {
    std::array<Key, 7> wrong;
    wrong.fill(k);
    ++wrong[0].id;
    ++wrong[1].target.revision;
    ++wrong[2].target.document;
    ++wrong[3].target.layer;
    wrong[4].mode = Mode::Partial;
    wrong[5].method = Method::GptImage;
    wrong[6].client = Client::Mcp;
    return wrong;
}

void jobs_and_recovery() {
    Session s(7, width, height);
    Dispatcher host(s);
    dab(s, 5, 6);
    dab(s, 20, 7);
    CHECK(s.undo().committed);
    const auto before = snapshot(s);
    const auto d = draft(s, Mode::Collaborate);
    const auto key = host.prepare(d, catalog).value();
    CHECK(!host.receive(key, collaboration()) && !host.progress(key, 12) && !host.fail(key));
    for (auto wrong : mismatches(key))
        CHECK(!host.dispatch(wrong, Consent::Granted, catalog) && !host.cancel(wrong));
    CHECK(host.dispatch(key, Consent::Granted, catalog));
    CHECK(!host.progress(key, -1) && host.progress(key, 37) && !host.progress(key, 37));
    CHECK(!host.progress(key, 36) && !host.progress(key, 101) && host.percent() == 37);
    CHECK(host.pause(key, true) && !host.pause(key, true) && host.phase() == Phase::Paused);
    CHECK(!host.receive(key, collaboration()) && !host.progress(key, 70));
    CHECK(host.pause(key, false) && host.progress(key, 100) && !host.review(key, View::Proposal));
    CHECK(host.fail(key) && host.phase() == Phase::Failed && snapshot(s) == before);
    const auto second = start(host, d);
    CHECK(key.id != second.id && !host.receive(key, collaboration()) && !host.fail(key));
    CHECK(host.pause(second, true) && host.cancel(second) && snapshot(s) == before);
    const auto current = start(host, d);
    for (auto retired : {key, second}) {
        CHECK(!host.cancel(retired) && !host.progress(retired, 99) && !host.receive(retired, collaboration()));
        CHECK(!host.accept({retired, 1}).committed && host.phase() == Phase::Running);
    }
    for (auto forged : mismatches(current)) CHECK(!host.receive(forged, collaboration()));
    for (int n = 0; n < 7; ++n) {
        auto op = collaboration();
        if (n == 0) op.operations[1].tool = static_cast<Tool>(99);
        if (n == 1) op.operations.back().dab.alpha = 1234;
        if (n == 2) op.operations.back().dab.x = 7; // partial intersection
        if (n == 3) op.operations.front().dab.alpha = 1;
        if (n == 4) op.operations.back().tool = Tool::NewLayer;
        if (n == 5) op.operations.front().tool = Tool::Erase;
        if (n == 6) op.operations.erase(op.operations.begin() + 2); // would leave no ink
        CHECK(!host.receive(current, std::move(op)));
    }
    CHECK(host.receive(current, collaboration()) && !host.receive(current, collaboration()));
    CHECK(!host.progress(current, 98) && host.percent() == 100);
    CHECK(!host.review(second, View::Proposal) && !host.reject(second));
    const auto approval = host.review(current, View::Proposal).value().approval;
    CHECK(approval && snapshot(s) == before);
    CHECK(host.accept(approval).committed && !host.accept(approval).committed);
    const auto& layers = s.document().layers();
    const auto& overlay = layers.canvas(layers.layer_at(2).id);
    CHECK(overlay.alpha(22, 6) == 17000 && overlay.alpha(5, 6) == 0);
    CHECK(layers.canvas(d.target.layer).alpha(5, 6) == 23000 && s.document().redo_depth() == 0);
    CHECK(s.undo().committed && snapshot(s).pixels == before.pixels);
    CHECK(!host.receive(current, collaboration()));
    dab(s, 4, 11);
    CHECK(s.undo().committed && snapshot(s).pixels == before.pixels);
}

void stale_and_recontact() {
    for (int change = 0; change < 6; ++change) {
        Session s(8, width, height);
        Dispatcher host(s);
        const auto& doc = s.document();
        dab(s, 9, 6);
        const auto key = start(host, draft(s, Mode::Partial));
        CHECK(host.receive(key, marks()));
        const auto approval = host.review(key, View::Proposal).value().approval;
        if (change == 0) {
            dab(s, 9, 6);
            CHECK(s.undo().committed);
        } else if (change == 1) {
            CHECK(s.set_locked(doc.target(), true) == Verdict::Ready);
        } else if (change == 2) {
            CHECK(s.create_layer(doc.target()) == Verdict::Ready);
            CHECK(s.select_layer(doc.target(), key.target.layer) == Verdict::Ready);
        } else if (change == 3) {
            CHECK(s.set_visible(doc.target(), false) == Verdict::Ready);
            CHECK(s.set_visible(doc.target(), true) == Verdict::Ready);
        } else if (change == 4) {
            CHECK(s.set_opacity(doc.target(), 0) == Verdict::Ready);
        } else {
            CHECK(s.create_layer(doc.target()) == Verdict::Ready);
        }
        const auto changed = snapshot(s);
        CHECK(host.accept(approval).verdict == Verdict::Stale && !host.review(key, View::Proposal));
        CHECK(host.reject(key) && snapshot(s) == changed);
    }
    for (auto end : {Event::End, Event::Cancel}) {
        Session s(9, width, height);
        Dispatcher host(s);
        const auto before = snapshot(s);
        const auto key = start(host, draft(s, Mode::Partial));
        CHECK(host.receive(key, marks()));
        const auto prior = host.review(key, View::Proposal).value().approval;
        CHECK(s.mapped_ink({Event::Begin, 57, {8, 5, 0, true}}, {}).verdict == Verdict::Ready);
        CHECK(host.accept(prior).verdict == Verdict::Busy);
        CHECK(!s.mapped_ink({end, 57, {}}, {}).committed && snapshot(s) == before);
        CHECK(host.accept(prior).verdict == Verdict::Invalid);
        const auto again = host.review(key, View::Proposal).value().approval;
        CHECK(!host.accept(prior).committed && host.accept(again).committed);
    }
}

Reply response(Mode mode) {
    switch (mode) {
    case Mode::Consult: return integration::Advice{"手前の影が濃く見えます。"};
    case Mode::RedPen: return RedPen{{{6, 4}, {11, 9}}, "斜めに。"};
    case Mode::Partial: return marks();
    case Mode::Collaborate: return collaboration();
    case Mode::Redraw:
    case Mode::Generate: return plane();
    }
    throw std::logic_error("unexpected mode");
}

input::PointerInput packet(const Session& s, Action action, int x, std::optional<unsigned> pressure) {
    const auto page = s.workspace().layout().canvas();
    return {input::Source::Pen, 13, action, page.x + x, page.y + 7, true, true, pressure};
}

enum class Gap { Zero, Missing, Foreign };
enum class End { Release, Cancel, CaptureLoss };

void ink_during_response() {
    int trials = 0;
    for (auto mode : modes) for (int arrival = 0; arrival < 4; ++arrival)
    for (auto gap : {Gap::Zero, Gap::Missing, Gap::Foreign})
    for (auto end : {End::Release, End::Cancel, End::CaptureLoss}) {
        Session live(10, width, height), control(11, width, height);
        Dispatcher host(live);
        for (auto* s : {&live, &control}) dab(*s, 5, 7);
        const auto before = snapshot(live);
        const auto& ui = live.workspace();
        const auto& doc = live.document();
        const auto key = start(host, draft(live, mode, mode == Mode::Generate ? 1u : 0u));
        auto reply = response(mode);
        for (int step = 0; step < 4; ++step) {
            auto p = packet(live, step ? Action::Update : Action::Down, step < 2 ? 5 : step == 2 ? 15 : 25,
                            step == 1 || step == 3 ? 512u : 0u);
            if (step == 2 && gap == Gap::Missing) p.pressure.reset();
            if (step == 2 && gap == Gap::Foreign) ++p.pointer;
            for (auto* s : {&live, &control}) {
                const auto r = s->pointer(p);
                if (p.pointer == 13) CHECK(r && r->verdict == Verdict::Ready && !r->committed);
                else CHECK(!r);
            }
            if (arrival == step) {
                const auto frozen = snapshot(live);
                const auto focus = ui.focus();
                const auto layout = ui.layout();
                CHECK(host.receive(key, std::move(reply)) && host.phase() == Phase::Received);
                CHECK(snapshot(live) == frozen && ui.focus() == focus && ui.layout() == layout);
                CHECK(!host.receive(key, response(mode)));
            }
            CHECK(ui.owner() == 13 && doc.drawing() && ui.target() == key.target);
            CHECK(host.accept({key, 1}).verdict == Verdict::Busy && !host.review(key, View::Proposal));
            CHECK(live.undo().verdict == Verdict::Busy && live.redo().verdict == Verdict::Busy);
            CHECK(!live.pointer(packet(live, Action::Down, 1, 1024)));
            CHECK(snapshot(live).pixels == snapshot(control).pixels);
            CHECK(doc.target() == before.target && doc.undo_depth() == before.undo);
        }
        const auto& ink = doc.layers().canvas(key.target.layer);
        CHECK(ink.alpha(5, 7) > 23000 && ink.alpha(25, 7) > 0);
        CHECK(ink.alpha(15, 7) == (gap == Gap::Foreign ? 32768 : 0));
        for (auto* s : {&live, &control}) {
            const auto finish = end == End::CaptureLoss ? s->capture_lost()
                : s->pointer(packet(*s, end == End::Release ? Action::Up : Action::Cancel, 25, 0));
            CHECK(finish && finish->verdict == Verdict::Ready && finish->committed == (end == End::Release));
        }
        CHECK(!ui.owner() && !doc.drawing() && doc.layers().layer_count() == 2);
        CHECK(snapshot(live).pixels == snapshot(control).pixels);
        if (end == End::Release) {
            CHECK(doc.target().revision == before.target.revision + 1 && doc.undo_depth() == before.undo + 1);
            CHECK(host.accept({key, 1}).verdict == Verdict::Stale && !host.review(key, View::Proposal));
            CHECK(live.undo().committed && snapshot(live).pixels == before.pixels);
            CHECK(host.accept({key, 1}).verdict == Verdict::Stale);
        } else {
            CHECK(snapshot(live) == before && !host.accept({key, 1}).committed);
            CHECK(host.review(key, View::Proposal));
        }
        CHECK(host.reject(key) && snapshot(live).pixels == before.pixels);
        ++trials;
    }
    CHECK(trials == 216);
}

void consent_during_contact() {
    Session s(12, width, height);
    Dispatcher host(s);
    auto key = host.prepare(draft(s, Mode::Partial), catalog).value();
    CHECK(s.pointer(packet(s, Action::Down, 5, 0)));
    CHECK(!host.dispatch(key, Consent::Granted, catalog));
    CHECK(s.pointer(packet(s, Action::Update, 12, 512)));
    CHECK(!host.dispatch(key, Consent::Granted, catalog));
    CHECK(s.pointer(packet(s, Action::Up, 12, 0)).value().committed);
    CHECK(!host.dispatch(key, Consent::Granted, catalog) && host.cancel(key));
    const auto before = snapshot(s);
    key = start(host, draft(s, Mode::Collaborate));
    CHECK(host.pause(key, true));
    CHECK(s.pointer(packet(s, Action::Down, 12, 512)));
    CHECK(host.cancel(key) && !host.receive(key, collaboration()));
    CHECK(s.capture_lost() && snapshot(s) == before);
    key = start(host, draft(s, Mode::Partial));
    dab(s, 17, 8);
    CHECK(!host.receive(key, marks()) && host.cancel(key));
    CHECK(s.undo().committed && snapshot(s).pixels == before.pixels);
}
} // namespace

namespace { int connected_cases(int argc, char** argv); }

int main(int argc, char** argv) {
    try {
        if (argc > 1) return connected_cases(argc, argv);
        routes_and_consent();
        selected_only();
        consultation_and_red_pen();
        replacement_review();
        partial_and_history();
        mask_oracle();
        limits_and_session_lifetime();
        jobs_and_recovery();
        stale_and_recontact();
        ink_during_response();
        consent_during_contact();
        std::cout << "aihost: 54 routes, 9198 mask checks, 216 contact interleavings, review and history passed\n";
        return connected_cases(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

namespace {
namespace pr = aiprovider;
namespace ap = aiprompt;
namespace ai = aiink;
namespace rgba = aiedit;
using Op = CommandId;

struct Offline final : pr::Transport {
    std::vector<pr::Packet> packets;
    std::vector<pr::Key> stops;
    pr::Failure failure{};
    bool stopped{true};
    pr::Failure submit(pr::Packet p) override {
        packets.push_back(std::move(p));
        return failure;
    }
    bool cancel(pr::Key k) override {
        stops.push_back(k);
        return stopped;
    }
};

pr::Endpoint offline_endpoint() {
    pr::Endpoint e;
    e.destination = "test-desk";
    e.image_tool = pr::Availability::Available;
    e.models = {
        {pr::Provider::CodexCLI, "pen", "筆", pr::Usage::Unmetered, true, true, {"low","high"}, "low", {}},
        {pr::Provider::GPTImage, "color", "彩色", pr::Usage::Quota, true, true, {}, {},
             {{"quality", std::string("quick"), true, {}, {}, {"quick","full"}, {}}}},
        {pr::Provider::ComfyUI, "wash", "水彩", pr::Usage::Quota, true, true, {}, {}, {}},
        {pr::Provider::GPTImage, "unpriced", "未確認", pr::Usage::Unknown, true, true, {}, {}, {}}
    };
    e.types = {{"Supply", {{"model","STRING"}}, {"STYLE"}, false},
               {"Result", {{"style","STYLE"},{"words","STRING"},{"count","INT"}}, {}, true}};
    e.workflows = {{"small", 7, true,
        {{4, "Supply", {}}, {9, "Result", {{"count", std::int64_t{1}, true, std::int64_t{1},
                                             std::int64_t{4}, {}, "回"}}}},
        {{4, 0, {9, "style"}}}, {4, "model"}, {9, "words"}, {}, {}}};
    return e;
}

const OperationInfo& operation(std::string_view name) {
    const auto* spec = find_operation(name);
    CHECK(spec);
    return *spec;
}

struct Coverage {
    std::set<Op> executed;
    std::array<std::size_t,3> calls{};
    std::size_t packets{}, bytes{};
    Outcome invoke(Controller& h, Client client, const Permit& p, const Call& c) {
        ++calls.at(static_cast<std::size_t>(client));
        switch (client) {
        case Client::Gui: return h.gui(p, c);
        case Client::Cli: return h.cli(p, c);
        case Client::Mcp: return h.mcp(p, c);
        }
        throw std::invalid_argument("client");
    }
    void record(const pr::Packet& packet) {
        ++packets;
        bytes += packet.alpha.size()*2 + packet.mask.size() + packet.json.size();
    }
    void record(const Offline& t) {
        for (const auto& p : t.packets) record(p);
    }
};
struct Rig {
    Offline transport;
    Controller host;
    Client client;
    Coverage& coverage;
    Permit permit{71, true, true, true, true, 4096u * 4096u, {}, "test-desk", true, true};
    std::uint64_t sequence{};

    Rig(Client c, Coverage& stats) : client(c), coverage(stats) {}
    ~Rig() { coverage.record(transport); }
    Target target() const {
        return host.session() ? host.session()->document().target() : Target{permit.document, 0, 0};
    }
    Call make(std::string_view name, Arguments a = {}, RequestId copy = 0) {
        const auto& spec = operation(name);
        return {spec.name, copy ? host.working_copy()->target() : target(),
                spec.sequenced ? ++sequence : 0, std::move(a), copy, spec.version};
    }
    Outcome run(const Call& c, Error expected = Error::None) {
        auto result = coverage.invoke(host, client, permit, c);
        if (result.error != expected) throw std::runtime_error(std::string(c.operation) + " expected " +
            std::string(problem(expected).code) + " got " + std::string(problem(result.error).code));
        if (result) coverage.executed.insert(operation(c.operation).id);
        return result;
    }
    Outcome call(std::string_view name, Arguments a = {}, RequestId copy = 0) {
        return run(make(name, std::move(a), copy));
    }
    void blank(int w = width, int h = height, bool bind = true) {
        const auto result = call("document.new", Paper{w,h});
        CHECK(result.status.target == Target{71,0,1});
        if (bind) CHECK(host.bind(offline_endpoint(), 1, transport));
    }
    std::shared_ptr<const Confirmation> prepare(const Instruction& d) {
        const auto out = call("ai.prepare", d);
        CHECK(out.status.phase == Phase::Prepared && out.status.origin == client && out.confirmation);
        const auto& r = *out.confirmation;
        CHECK(r.provider.key.id == out.status.request && r.provider.key.target == target());
        CHECK(r.prompt->options.target == target() && r.prompt->text == r.provider.request.instruction);
        CHECK(r.prompt->destination == r.provider.destination && r.prompt->catalog_revision == 1);
        permit.send = r.provider.key;
        return out.confirmation;
    }
    static Send consent(const Confirmation& r) {
        return {r.provider.key.id, r.prompt->catalog_revision, r.prompt->usage, true,
                r.provider.key.output == pr::Output::Image, r.prompt->usage == ap::Usage::Quota};
    }
    pr::Key start(const Instruction& d) {
        const auto before = transport.packets.size();
        const auto r = prepare(d);
        CHECK(transport.packets.size() == before);
        const auto out = call("ai.send", consent(*r));
        CHECK(out.status.phase == Phase::Running && transport.packets.size() == before + 1);
        CHECK(transport.packets.back().key == r->provider.key);
        return r->provider.key;
    }
    Outcome finish(pr::Key key, Delivery payload) {
        CHECK(host.receive(key, std::move(payload)));
        const auto done = call("ai.advance", Step{key.id,4352});
        CHECK(done.status.can_compare);
        return call("ai.compare", Compare{key.id});
    }
};

Instruction instruction(ap::Mode mode, ap::Path path = ap::Path::CodexDirect) {
    Instruction d;
    d.mode = mode;
    d.path = path;
    d.text = "風の方向を残す。\r\n「雲」の間隔は？ & \"空\"";
    if (path == ap::Path::CodexDirect) {
        d.model = "pen";
        d.effort = "low";
    } else if (path == ap::Path::GptImage) d.model = "color";
    else {
        d.model = "wash";
        d.workflow = "small";
    }
    if (mode == ap::Mode::Consult || mode == ap::Mode::Generate) d.context.scope = ap::Scope::TextOnly;
    if (mode == ap::Mode::PartialEdit) {
        d.context.scope = ap::Scope::Rectangle;
        d.context.region = crop;
    }
    return d;
}

StrokeBatch trace() {
    return {2, 1, false, {{4,4,60000},{13,7,25000},{15,7,0},{19,8,65535},{26,9,20000}}};
}

Raster solid(int w, int h, rgba::Rgba8 color) {
    return {w, h, std::vector<rgba::Rgba8>(static_cast<std::size_t>(w*h), color)};
}

Pixel enlarged(rgba::Rgba8 p) {
    return {static_cast<std::uint16_t>(p.r * 257), static_cast<std::uint16_t>(p.g * 257),
            static_cast<std::uint16_t>(p.b * 257), static_cast<std::uint16_t>(p.a * 257)};
}

void check_plane(const Outcome& rendered, rgba::ImageView plane) {
    CHECK(rendered.width == plane.width && rendered.height == plane.height);
    CHECK(rendered.pixels.size() == plane.pixels.size());
    for (std::size_t i = 0; i < plane.pixels.size(); ++i)
        CHECK(rendered.pixels[i] == enlarged(plane.pixels[i]));
}

State blank_parity(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank(width, height, false);
    const auto before = r.call("document.inspect");
    CHECK(before.status.layers == 1 && before.status.undo == 0 && !before.status.drawing);
    const auto original = r.call("document.preview", Thumbnail{});
    CHECK(std::ranges::all_of(original.pixels, [](auto p) { return p == Pixel{65535,65535,65535}; }));
    const auto batch = r.make("ink.stroke", trace());
    const auto edit = r.run(batch);
    CHECK(edit.status.undo == 1 && edit.status.target.revision == 1 && !edit.damage.empty());
    const auto full = r.call("document.preview", Thumbnail{1});
    const auto reduced = r.call("document.preview", Thumbnail{3});
    CHECK(reduced.width == 11 && reduced.height == 5);
    for (int y = 0; y < reduced.height; ++y) for (int x = 0; x < reduced.width; ++x)
        CHECK(reduced.pixels[std::size_t(y*reduced.width+x)] == full.pixels[std::size_t(y*3*width+x*3)]);
    CHECK(full.pixels[std::size_t(7*width+16)].r == 65535);
    const auto revise = r.call("ink.stroke", StrokeBatch{2,1,true,{{4,4,65535}}});
    CHECK(revise.status.undo == 2 && r.call("document.preview", Thumbnail{}).pixels[4*width+4].r == 65535);
    CHECK(r.call("history.undo").status.redo == 1);
    CHECK(r.call("document.preview", Thumbnail{}).pixels == full.pixels);
    CHECK(r.call("history.redo").status.undo == 2);
    const auto added = r.call("layer.new").added;
    CHECK(added != 1 && added == r.target().layer);
    CHECK(r.call("layer.select", LayerChoice{1}).status.target.layer == 1);
    CHECK(r.transport.packets.empty() && r.host.catalog().models.empty());
    return snapshot(*r.host.session());
}

void authority_and_retries(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank();
    const auto original = snapshot(*r.host.session());
    auto req = r.make("ink.stroke", trace());
    r.permit.edit = false;
    CHECK(!r.call("document.preview", Thumbnail{2}).pixels.empty());
    r.run(req, Error::Denied);
    r.permit.edit = true;
    auto wrong = r.permit;
    ++wrong.document;
    CHECK(coverage.invoke(r.host, client, wrong, req).error == Error::Denied);
    wrong = r.permit;
    wrong.max_pixels = 1;
    CHECK(coverage.invoke(r.host, client, wrong, req).error == Error::Denied);
    wrong = r.permit;
    wrong.operation = "history.undo";
    CHECK(coverage.invoke(r.host, client, wrong, req).error == Error::Denied);
    CHECK(snapshot(*r.host.session()) == original);
    (void)r.run(req); // discard the acknowledgement
    const auto committed = snapshot(*r.host.session());
    CHECK(committed.undo == 1 && committed.target.revision == 1);
    CHECK(r.run(req).replayed);
    CHECK(coverage.invoke(r.host, Client::Mcp, r.permit, req).replayed);
    std::get<StrokeBatch>(req.arguments).points.back().x -= 1;
    r.run(req, Error::Sequence);
    req.target = r.target();
    r.run(req, Error::Sequence);
    req.sequence = ++r.sequence;
    req.version = 2;
    r.run(req, Error::Unsupported);
    req.version = 1;
    req.operation = "input.inject";
    r.run(req, Error::UnknownOperation);
    req.operation = "ink.stroke";
    req.arguments = LayerChoice{1};
    r.run(req, Error::Invalid);
    for (int pressure : {-1, 65536, high}) {
        auto bad = trace();
        bad.points.back().pressure = pressure;
        r.run(r.make("ink.stroke", bad), Error::Invalid);
    }
    auto bad = trace();
    bad.points.back().x = width;
    r.run(r.make("ink.stroke", bad), Error::Invalid);
    bad = trace();
    bad.spacing = 3;
    r.run(r.make("ink.stroke", bad), Error::Invalid);
    r.run(r.make("document.preview", Thumbnail{0}), Error::Invalid);
    r.run(r.make("document.new", Paper{7,5}), Error::Busy);
    CHECK(snapshot(*r.host.session()) == committed && r.transport.packets.empty());
}

// Only the client's acknowledgement is lost. The owner can ask another
// adapter for the original commit, even following a manual edit or Undo.
void receipt_after_takeover(Client client, Coverage& coverage) {
    Session s(71,width,height);
    Controller h(s);
    Permit policy{71,true,true,false,false,4096,{},"",false,false};
    policy.owner = 45;
    const auto target = s.document().target();
    Call batch{"ink.stroke",target,1,trace()};
    const auto result = coverage.invoke(h,client,policy,batch);
    CHECK(result && result.acknowledgement && !result.replayed);
    CHECK(result.acknowledgement->target == s.document().target());
    CHECK(result.acknowledgement->undo == 1 && result.acknowledgement->operation == batch.operation);
    const auto inspect = Call{"document.inspect",target,0};
    auto wrong = policy;
    ++wrong.owner;
    CHECK(coverage.invoke(h,client,wrong,batch).error == Error::Denied);
    CHECK(!coverage.invoke(h,client,wrong,inspect).acknowledgement);
    auto revoked = policy;
    revoked.read = false;
    const auto hidden = coverage.invoke(h,client,revoked,batch);
    CHECK(hidden.error == Error::Denied && !hidden.status.target.document && !hidden.acknowledgement);
    revoked.read = true;
    revoked.edit = false;
    CHECK(coverage.invoke(h,client,revoked,batch).error == Error::Denied);
    CHECK(coverage.invoke(h,client,revoked,inspect).acknowledgement == result.acknowledgement);
    CHECK(h.pen({Event::Begin,14,{22,4,52000,true}}).verdict == Verdict::Ready);
    CHECK(h.pen({Event::End,14,{}}).committed);
    for (auto adapter : clients) {
        const auto before = snapshot(s);
        const auto retry = coverage.invoke(h,adapter,policy,batch);
        CHECK(retry && retry.replayed && retry.acknowledgement == result.acknowledgement);
        CHECK(retry.status.target == before.target && retry.status.target != retry.acknowledgement->target);
        CHECK(snapshot(s) == before);
        if (s.document().undo_depth()) CHECK(s.undo().committed);
    }
    CHECK(!s.document().undo_depth() && s.document().redo_depth() == 2);
    const auto restored = snapshot(s);
    CHECK(coverage.invoke(h,client,policy,{"history.redo",s.document().target(),2}));
    CHECK(coverage.invoke(h,client,policy,batch).error == Error::Sequence);
    CHECK(s.undo().committed && snapshot(s).pixels == restored.pixels);
}

void scoped_layers(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank();
    r.call("ink.stroke",trace());
    const auto drawn = r.call("document.preview",Thumbnail{});
    const auto before = snapshot(*r.host.session());
    r.run(r.make("layer.opacity",LayerOpacity{-1}),Error::Invalid);
    r.run(r.make("layer.opacity",LayerOpacity{65536}),Error::Invalid);
    CHECK(snapshot(*r.host.session()) == before);
    CHECK(!r.call("layer.opacity",LayerOpacity{32768}).damage.empty());
    const auto light = r.call("document.preview",Thumbnail{});
    CHECK(light.pixels[4*width+4].r > drawn.pixels[4*width+4].r);
    CHECK(r.call("layer.visible",LayerFlag{false}).damage.bottom == height);
    const auto hidden = r.call("document.preview",Thumbnail{});
    CHECK(std::ranges::all_of(hidden.pixels,[](Pixel value){ return value.r == 65535; }));
    r.run(r.make("ai.prepare",instruction(ap::Mode::Redline)),Error::Invalid);
    r.call("layer.visible",LayerFlag{true});
    r.call("layer.opacity",LayerOpacity{65535});
    CHECK(r.call("document.preview",Thumbnail{}).pixels == drawn.pixels);
    const auto job = r.prepare(instruction(ap::Mode::Redline));
    r.call("layer.lock",LayerFlag{true});
    CHECK(r.call("document.inspect").layers.front().locked);
    const auto locked = snapshot(*r.host.session());
    r.run(r.make("ink.stroke",trace()),Error::Invalid);
    r.run(r.make("history.undo"),Error::Invalid);
    auto stale = r.make("ai.send",Rig::consent(*job));
    stale.target = job->provider.key.target;
    r.run(stale,Error::Stale);
    CHECK(snapshot(*r.host.session()) == locked && r.transport.packets.empty());
    auto stop = r.make("ai.cancel",Job{job->provider.key.id});
    stop.target = job->provider.key.target;
    r.run(stop);
    r.call("layer.lock",LayerFlag{false});

    const auto grant = r.permit;
    r.permit.region = crop;
    r.run(r.make("document.preview",Thumbnail{4}),Error::Denied);
    r.run(r.make("layer.new"),Error::Denied);
    r.run(r.make("history.undo"),Error::Denied);
    r.run(r.make("ink.stroke", StrokeBatch{2,1,false,{{5,6,50000}}}),Error::Denied);
    r.run(r.make("ai.direct", LocalPlan{{},{ai::Line{ai::Tool::Brush,1,1,{{6,6}}}}}),Error::Denied);
    r.run(r.make("ai.prepare",instruction(ap::Mode::FullRedraw)),Error::Denied);
    const auto scoped = r.call("document.preview",Thumbnail{3,crop});
    CHECK(scoped.width == 7 && scoped.height == 4);
    for (int y = 0; y < scoped.height; ++y) for (int x = 0; x < scoped.width; ++x)
        CHECK(scoped.pixels[std::size_t(y*scoped.width+x)] ==
              drawn.pixels[std::size_t((crop.top+y*3)*width+crop.left+x*3)]);
    const auto request = r.prepare(instruction(ap::Mode::PartialEdit));
    auto send = r.make("ai.send",Rig::consent(*request));
    r.permit.region->left++;
    CHECK(!r.call("document.inspect").confirmation);
    r.run(send,Error::Denied);
    r.permit.region = crop;
    ++r.permit.owner;
    r.run(send,Error::Denied);
    CHECK(!r.call("document.inspect").status.request && r.transport.packets.empty());
    r.permit.owner = grant.owner;
    r.run(send);
    CHECK(r.transport.packets.size() == 1 && r.transport.packets.front().alpha.size() == 231);
    r.call("ai.cancel",Job{request->provider.key.id});
    const auto accepted = r.call("ink.stroke",StrokeBatch{2,1,false,{{6,6,50000}}});
    CHECK(accepted.status.undo == 2 && accepted.damage.left == crop.left);
}

// An acknowledgement may arrive after an edit has committed. Vary only a
// logical delivery deadline, without sleeps, network or a transport SDK.
void retry_deadlines(Client client, Coverage& coverage) {
    for (int deadline : {1,4,8}) {
        Rig r(client,coverage);
        r.blank(width,height,false);
        int retries{}, duplicates{};
        for (int delay=1;delay<=8;++delay) {
            auto batch = trace();
            batch.points[0].pressure = 12000 + delay;
            auto command = r.make("ink.stroke",batch);
            const auto before = r.target();
            (void)r.run(command);
            const auto committed = snapshot(*r.host.session());
            CHECK(committed.target.revision == before.revision+1);
            if (delay > deadline) {
                ++retries;
                const auto again = r.run(command);
                if (!again.replayed || snapshot(*r.host.session()) != committed) ++duplicates;
            }
        }
        CHECK(retries == 8-deadline && duplicates == 0 && r.target().revision == 8);
        CHECK(r.host.session()->document().undo_depth() == 8);
    }
}

void large_sheet(Client client,Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(4096,4096,false);
    const auto stroke = r.call("ink.stroke",StrokeBatch{2,1,false,{{4088,4091,50000},{4095,4095,60000}}});
    CHECK(stroke.status.undo == 1 && stroke.damage.right == 4096 && stroke.damage.bottom == 4096);
    const auto thumb = r.call("document.preview",Thumbnail{64});
    CHECK(thumb.pixels.size() == 4096);
    const Bounds region{4080,4080,4096,4096};
    const auto tile = r.call("document.preview",Thumbnail{1,region});
    CHECK(tile.width == 16 && tile.height == 16);
    CHECK(tile.pixels.back().r == 5535);
    CHECK(r.call("document.preview",Thumbnail{5,region}).pixels.back() == tile.pixels.back());
    r.run(r.make("document.preview",Thumbnail{1,Bounds{-1,3,7,8}}),Error::Invalid);
    r.run(r.make("document.preview",Thumbnail{1,Bounds{0,0,high,high}}),Error::Invalid);
    r.run(r.make("document.preview",Thumbnail{}),Error::Limit);
    auto bad = trace();
    bad.points.front().x = high;
    r.run(r.make("ink.stroke",bad),Error::Invalid);
    r.run(r.make("ink.stroke",StrokeBatch{1,1,false,{{0,0,10000},{4095,4095,10000}}}),Error::Limit);
    CHECK(r.call("history.undo").status.undo == 0);
    CHECK(r.host.session()->document().layers().canvas(1).tile_count() == 0);
}

void freeform_and_consent(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank();
    auto choices = r.call("ai.catalog");
    CHECK(choices.offers && choices.offers->models.size() == 3);
    CHECK(choices.endpoint->workflows.front().edges.size() == 1);
    CHECK(choices.offers->models[0].efforts.size() == 2);
    const auto before = snapshot(*r.host.session());
    auto d = instruction(ap::Mode::Consult);
    d.effort = "other";
    r.run(r.make("ai.prepare", d), Error::Invalid);
    d.effort = "low";
    d.context.references = {2};
    r.run(r.make("ai.prepare", d), Error::Unsupported);
    d.context.references.clear();
    const auto review = r.prepare(d);
    const auto key = review->provider.key;
    d.text.clear();
    CHECK(!r.host.bind(offline_endpoint(), 2, r.transport));
    const auto fixed = r.call("document.inspect").confirmation;
    CHECK(fixed && fixed->prompt->text == "風の方向を残す。\n「雲」の間隔は？ & \"空\"");
    Send s = Rig::consent(*review);
    auto no = s;
    no.send = false;
    r.run(r.make("ai.send", no), Error::Denied);
    no = s;
    ++no.catalog_revision;
    r.run(r.make("ai.send", no), Error::Stale);
    r.permit.destination = "unlisted";
    r.run(r.make("ai.send", s), Error::Denied);
    r.permit.destination = "test-desk";
    ++r.permit.send.id;
    r.run(r.make("ai.send", s), Error::Denied);
    r.permit.send = key;
    CHECK(r.transport.packets.empty());
    const auto call = r.make("ai.send", s);
    CHECK(r.run(call).status.phase == Phase::Running);
    CHECK(r.run(call).replayed);
    r.run(r.make("ai.send", s), Error::WrongPhase);
    CHECK(r.transport.packets.size() == 1 && r.transport.packets.front().alpha.empty());
    CHECK(r.transport.packets.front().json == fixed->provider.json);
    CHECK(r.host.progress(key, 15) && !r.host.progress(key, 15) && !r.host.progress(key, 14));
    CHECK(r.call("document.inspect").status.percent == 15);
    CHECK(!r.host.receive(key, solid(width,height,{})));
    CHECK(!r.host.receive(key, integration::Advice{std::string("a\0b",3)}));
    const std::string answer = "雲を右に寄せる案と\n中央を空ける案を比べる。";
    const auto reply = r.finish(key, integration::Advice{answer});
    CHECK(reply.answer == answer && !reply.approval.review && reply.pixels.empty());
    CHECK(!r.host.receive(key, integration::Advice{"再送"}));
    r.run(r.make("ai.accept", Adopt{key.id,1,Surface::Manuscript}), Error::WrongPhase);
    r.call("ai.reject", Job{key.id});
    CHECK(snapshot(*r.host.session()) == before);
}

ai::Program annotation(pr::Key k) {
    return {k.id, k.target, {ai::Line{ai::Tool::Red, 1, 1, {{6,7},{18,7}}},
                             ai::Comment{15,8,"方向を合わせる"}}};
}

void redline_and_copy(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank();
    r.call("ink.stroke", StrokeBatch{1,0,false,{{6,7,65535},{12,7,65535}}});
    const auto original = snapshot(*r.host.session());
    const auto k = r.start(instruction(ap::Mode::Redline));
    auto wrong = annotation(k);
    ++wrong.request;
    CHECK(!r.host.receive(k, std::move(wrong)));
    const auto shown = r.finish(k, annotation(k));
    const auto red = Pixel{65535,0,0,65535};
    CHECK(shown.approval.destination == Surface::WorkingCopy);
    CHECK(shown.pixels[7*width+9] == red && shown.comments.size() == 1);
    CHECK(shown.comments[0].x == 15 && shown.comments[0].text == "方向を合わせる");
    for (bool comments : {false, true}) for (auto view : {View::Original, View::Proposal}) {
        const auto toggle = r.call("ai.compare", Compare{k.id,view,comments});
        CHECK(toggle.comments.empty() == !comments);
        CHECK((toggle.pixels[7*width+9] == red) == (view == View::Proposal));
    }
    const auto thumb = r.call("ai.compare", Compare{k.id,View::Proposal,false,2});
    CHECK(thumb.width == 16 && !thumb.approval.review);
    r.run(r.make("ai.accept",shown.approval),Error::WrongPhase);
    CHECK(r.call("ai.compare", Compare{k.id}).approval.review > shown.approval.review);
    r.call("ai.hide", Job{k.id});
    r.run(r.make("ai.accept",shown.approval),Error::WrongPhase);
    const auto permit = r.call("ai.compare", Compare{k.id}).approval;
    auto other = permit;
    other.destination = Surface::Manuscript;
    r.run(r.make("ai.accept",other),Error::WrongPhase);
    const auto adopt = r.make("ai.accept",permit);
    r.permit.adopt = false;
    r.run(adopt,Error::Denied);
    CHECK(!r.host.working_copy());
    r.permit.adopt = true;
    const auto accepted = r.run(adopt);
    CHECK(accepted.status.copy == k.id && accepted.added == 2);
    CHECK(r.run(adopt).replayed);
    const auto* copy = r.host.working_copy();
    CHECK(copy && copy->undo_depth() == 1 && copy->layer_count() == 2);
    CHECK(copy->target().layer == k.target.layer && !copy->layer_at(0).info.visible);
    check_plane(shown, copy->layer_at(1).image);
    CHECK(snapshot(*r.host.session()) == original);
    r.call("history.undo", {}, k.id);
    CHECK(copy->layer_count() == 1 && copy->layer_at(0).info.visible && copy->redo_depth() == 1);
    r.call("history.redo", {}, k.id);
    CHECK(copy->layer_at(1).info.id != accepted.added);
    check_plane(shown, copy->layer_at(1).image);
    const auto selected = r.call("document.inspect", {}, k.id).layers.at(1).info.id;
    r.call("layer.select", LayerChoice{selected}, k.id);
    CHECK(r.call("document.preview", Thumbnail{}, k.id).pixels == shown.pixels);
    Patch patch{{8,7,10,8},solid(2,1,{0,0,255,255}),{0,255}};
    const auto patch_call = r.make("copy.patch",patch,k.id);
    const auto changed = r.run(patch_call);
    CHECK(changed.changed == 1 && changed.damage.left == 9 && changed.status.undo == 2);
    CHECK(copy->layer_at(2).image.pixels[7*width+8] == rgba::Rgba8{255,0,0,255});
    CHECK(copy->layer_at(2).image.pixels[7*width+9] == rgba::Rgba8{0,0,255,255});
    const auto repeated = r.run(patch_call);
    CHECK(repeated.replayed && repeated.acknowledgement == changed.acknowledgement);
    CHECK(repeated.status.undo == 2 && repeated.added == changed.added);
    auto altered = patch_call;
    std::get<Patch>(altered.arguments).mask[0] = 1;
    r.run(altered,Error::Sequence);
    r.call("history.undo",{},k.id);
    check_plane(shown,copy->layer_at(1).image);
    r.call("history.redo",{},k.id);
    CHECK(!r.host.take_copy(k.id+1));
    auto detached = r.host.take_copy(k.id);
    CHECK(detached && !r.host.working_copy() && detached->undo_depth() == 2);
    CHECK(snapshot(*r.host.session()) == original);
    r.call("ink.stroke",trace());
    CHECK(detached->undo(detached->target()).committed);
    check_plane(shown,detached->layer_at(1).image);
}

std::vector<ai::Command> program() {
    return {ai::Line{ai::Tool::Brush,2,1,{{5,6,65535},{10,6,65535}}},
            ai::NewLayer{}, ai::Line{ai::Tool::Brush,1,0,{{18,6,65535}}},
            ai::Opacity{32768}, ai::Visibility{false}, ai::Visibility{true}, ai::SelectLayer{1},
            ai::Line{ai::Tool::Eraser,1,1,{{5,6,65535}}}};
}

std::vector<Pixel> local_and_injected_commands(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank();
    const auto original = snapshot(*r.host.session());
    auto bad = program();
    bad.push_back(std::monostate{});
    r.run(r.make("ai.direct", LocalPlan{{},bad}),Error::Invalid);
    CHECK(snapshot(*r.host.session()) == original);
    const auto batch = r.make("ai.direct", LocalPlan{{},program()});
    const auto request = r.run(batch).status.request;
    CHECK(request && r.transport.packets.empty());
    const auto repeat = r.run(batch);
    CHECK(repeat.replayed && repeat.status.request == request);
    auto conflict = batch;
    std::get<ai::Line>(std::get<LocalPlan>(conflict.arguments).commands[0]).points[0].pressure = 44000;
    r.run(conflict,Error::Sequence);
    const auto first_step = r.make("ai.advance", Step{request,1});
    CHECK(!r.run(first_step).status.can_compare);
    const auto duplicate = r.run(first_step);
    CHECK(duplicate.replayed && !duplicate.status.completed_commands);
    auto swapped = first_step;
    swapped.operation = "ai.replay";
    r.run(swapped,Error::Sequence);
    swapped = first_step;
    ++std::get<Step>(swapped.arguments).steps;
    r.run(swapped,Error::Sequence);
    r.call("ai.pause", Job{request});
    r.run(r.make("ai.advance", Step{request,2}),Error::Busy);
    r.call("ai.resume", Job{request});
    auto partial = r.call("ai.advance", Step{request,1});
    CHECK(partial.status.completed_commands == 1);
    r.run(r.make("ai.compare", Compare{request}),Error::WrongPhase);
    CHECK(r.call("ai.advance", Step{request,12}).status.can_compare);
    const auto first = r.call("ai.compare", Compare{request});
    CHECK(first.pixels[6*width+5].a == 0 && first.pixels[6*width+8].a == 65535);
    CHECK(first.pixels[6*width+18].a == 32896);
    CHECK(!r.call("ai.replay", Step{request,2}).status.can_compare);
    CHECK(r.call("ai.advance", Step{request,30}).status.can_compare);
    const auto replay = r.call("ai.compare", Compare{request});
    CHECK(replay.pixels == first.pixels && replay.approval.review > first.approval.review);
    r.run(r.make("ai.accept",first.approval),Error::WrongPhase);
    r.call("ai.reject",Job{request});
    CHECK(r.transport.packets.empty() && snapshot(*r.host.session()) == original);

    const auto key = r.start(instruction(ap::Mode::Collaborate));
    CHECK(r.host.progress(key,19));
    r.call("ai.pause", Job{key.id});
    CHECK(!r.host.progress(key,20) && !r.host.receive(key, ai::Program{key.id,key.target,program()}));
    r.call("ai.resume", Job{key.id});
    const auto result = r.finish(key,ai::Program{key.id,key.target,program()});
    CHECK(result.pixels == first.pixels);
    r.call("ai.accept",result.approval);
    check_plane(first, r.host.working_copy()->layer_at(1).image);
    CHECK(snapshot(*r.host.session()) == original && r.transport.packets.size() == 1);
    const auto again = r.call("ai.direct", LocalPlan{{},program()}).status.request;
    r.call("ai.advance",Step{again,20});
    const auto next = r.call("ai.compare", Compare{again});
    r.run(r.make("ai.accept",next.approval),Error::Busy);
    r.call("ai.cancel",Job{again});
    check_plane(first,r.host.working_copy()->layer_at(1).image);
    return first.pixels;
}

void masked_replacement(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank(7,5);
    r.call("ink.stroke", StrokeBatch{1,1,false,{{1,2,65535},{5,2,65535}}});
    const auto source = snapshot(*r.host.session());
    auto d = instruction(ap::Mode::PartialEdit,ap::Path::GptImage);
    d.context = {ap::Scope::Mask,{1,1,6,4},std::vector<std::uint8_t>(15,0),{}};
    d.context.mask[6] = 128;
    d.context.mask[8] = 255;
    d.settings.emplace(pr::Port{0,"quality"},std::string("full"));
    auto review = r.prepare(d);
    CHECK(review->provider.request.settings == d.settings);
    const auto key = review->provider.key;
    const auto approved = Rig::consent(*review);
    auto no = approved;
    no.generate = false;
    r.run(r.make("ai.send",no),Error::Denied);
    no = approved;
    no.quota = false;
    r.run(r.make("ai.send",no),Error::Denied);
    r.permit.quota = false;
    r.run(r.make("ai.send",approved),Error::Denied);
    r.permit.quota = true;
    CHECK(r.transport.packets.empty());
    r.call("ai.send",approved);
    const auto& p = r.transport.packets.front();
    CHECK(p.mask == d.context.mask && p.alpha.size() == 15 && p.key == key);
    for (std::size_t i=0;i<15;++i) CHECK(p.alpha[i] == d.context.mask[i]*257);
    CHECK(!r.host.receive(key,solid(7,5,{})) && !r.host.receive(key,marks()));
    auto response = solid(5,3,{255,0,0,255});
    response.pixels[8] = {0,0,0,0};
    const auto candidate = r.finish(key,std::move(response));
    CHECK(candidate.changed == 2 && candidate.damage.left == 2 && candidate.damage.top == 2);
    CHECK(candidate.damage.right == 5 && candidate.damage.bottom == 3);
    CHECK(candidate.pixels[6] == Pixel{32896,0,0,65535} && candidate.pixels[7] == Pixel{0,0,0,65535});
    CHECK(candidate.pixels[8] == Pixel{0,0,0,0});
    const auto delta = r.call("ai.compare",Compare{key.id,View::Difference});
    CHECK(delta.pixels[6].r == 32896 && delta.pixels[8].a == 65535 && !delta.approval.review);
    const auto old = r.call("ai.compare",Compare{key.id,View::Original});
    CHECK(old.pixels[8].a == 65535);
    r.run(r.make("ai.accept",candidate.approval),Error::WrongPhase);
    r.call("ai.accept",r.call("ai.compare",Compare{key.id}).approval);
    const auto* copy = r.host.working_copy();
    for (std::size_t i=0;i<35;++i) {
        const auto from = copy->layer_at(0).image.pixels[i];
        const auto to = copy->layer_at(1).image.pixels[i];
        if (i == 16) CHECK(to == rgba::Rgba8{128,0,0,255});
        else if (i == 18) CHECK(to == rgba::Rgba8{});
        else CHECK(from == to);
    }
    CHECK(snapshot(*r.host.session()) == source);
    r.call("history.undo", {}, key.id);
    CHECK(copy->layer_at(0).image.pixels[18].a == 255 && copy->layer_count() == 1);
    r.call("history.redo", {}, key.id);
    CHECK(copy->layer_at(1).image.pixels[18].a == 0);
}

// Independent floating-point oracle for the colour calculation. Use the
// public brush to measure 16-bit coverage, including gaps and feathered edges.
std::vector<rgba::Rgba8> expected_stroke(rgba::ImageView base, const StrokeBatch& batch) {
    Canvas mask(base.width,base.height);
    std::vector<Sample> samples;
    for (auto pt : batch.points)
        samples.push_back({pt.x,pt.y,static_cast<std::uint16_t>(pt.pressure),true});
    (void)draw_stroke(mask,{batch.radius,batch.spacing,false},samples);
    std::vector<rgba::Rgba8> pixels(base.pixels.begin(),base.pixels.end());
    const auto rgb = batch.color.value_or(InkColor{});
    for (int y=0; y<base.height; ++y) for (int x=0; x<base.width; ++x) {
        auto& p = pixels[std::size_t(y*base.width+x)];
        const auto rate = mask.alpha(x,y)/65535.0L;
        const auto original = (1-rate)*p.a/255;
        const auto ink = batch.eraser ? 0.L : rate;
        const auto opacity = original+ink;
        p.a = static_cast<std::uint8_t>(std::lround(255*opacity));
        if (!p.a) continue;
        auto mix = [&](int was, int brush) {
            return static_cast<std::uint8_t>(std::lround((was*original+brush*ink)/opacity));
        };
        p.r = mix(p.r,rgb.r);
        p.g = mix(p.g,rgb.g);
        p.b = mix(p.b,rgb.b);
    }
    return pixels;
}

void revise_color_layer(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(9,5);
    r.call("ink.stroke",StrokeBatch{6,1,false,{{4,2,65535}}});
    const auto manuscript = snapshot(*r.host.session());
    auto d = instruction(ap::Mode::PartialEdit,ap::Path::GptImage);
    d.context = {ap::Scope::Mask,{1,1,8,4},std::vector<std::uint8_t>(21,255),{}};
    d.context.mask[7] = 0;
    d.context.mask[8] = 127;
    const auto k = r.start(d);
    const auto candidate = r.finish(k,solid(7,3,{30,60,90,0}));
    const auto accepted = r.call("ai.accept",candidate.approval);
    const auto id = k.id;
    const auto& doc = *r.host.working_copy();
    CHECK(accepted.acknowledgement->target == doc.target() && accepted.acknowledgement->copy == id);
    CHECK(accepted.status.target == manuscript.target && accepted.acknowledgement->undo == 1);
    const auto first = doc.layer_at(1).image;
    CHECK(first.pixels[19].a == 255 && first.pixels[20].a == 128 && first.pixels[23].a == 0);
    const std::vector<rgba::Rgba8> base(first.pixels.begin(),first.pixels.end());
    const StrokeBatch color{1,1,false,{{5,2,129},{5,2,0},{1,2,22000},{2,2,32003}},InkColor{250,65,122}};
    r.run(r.make("ink.stroke",color),Error::Unsupported);
    r.run(r.make("ink.stroke",color,id),Error::Invalid); // still on the hidden source
    r.call("layer.select",LayerChoice{accepted.added},id);
    r.call("layer.lock",LayerFlag{true},id);
    r.run(r.make("ink.stroke",color,id),Error::Invalid);
    r.call("layer.lock",LayerFlag{false},id);
    auto faint = color;
    faint.points = {{5,2,128}};
    r.run(r.make("ink.stroke",faint,id),Error::NoChange);
    CHECK(doc.undo_depth() == 1 && doc.layer_count() == 2);
    const auto painted = expected_stroke(doc.layer_at(1).image,color);
    const auto call = r.make("ink.stroke",color,id);
    const auto result = r.run(call);
    CHECK(result.added && result.status.undo == 2 && r.run(call).replayed);
    auto different = call;
    std::get<StrokeBatch>(different.arguments).color->r--;
    r.run(different,Error::Sequence);
    CHECK(std::ranges::equal(doc.layer_at(2).image.pixels,painted));
    CHECK(painted[23].a == 1 && painted[23].r == 250 && painted[19].r > 0);
    CHECK(!doc.layer_at(1).info.visible && doc.layer_at(2).info.visible);
    r.call("layer.select",LayerChoice{result.added},id);
    StrokeBatch erase{1,1,true,{{1,2,65535},{2,2,129}}};
    const auto erased = expected_stroke(doc.layer_at(2).image,erase);
    erase.color = InkColor{};
    r.run(r.make("ink.stroke",erase,id),Error::Unsupported);
    erase.color.reset();
    CHECK(r.call("ink.stroke",erase,id).status.undo == 3);
    CHECK(std::ranges::equal(doc.layer_at(3).image.pixels,erased) && erased[19].a == 0);
    for (const auto* expected : {&painted,&base}) {
        const auto revision = doc.target().revision;
        r.call("history.undo",{},id);
        const auto current = doc.layer_at(doc.layer_count()-1);
        CHECK(doc.target().revision == revision+1 && doc.target().layer == current.info.id);
        CHECK(current.info.visible && std::ranges::equal(current.image.pixels,*expected));
        check_plane(r.call("document.preview",Thumbnail{},id),current.image);
    }
    for (const auto* expected : {&painted,&erased}) {
        const auto old = doc.target();
        r.call("history.redo",{},id);
        const auto current = doc.layer_at(doc.layer_count()-1);
        CHECK(doc.target().revision == old.revision+1 && current.info.visible);
        CHECK(!doc.layer_at(doc.layer_count()-2).info.visible);
        CHECK(std::ranges::equal(current.image.pixels,*expected));
    }
    CHECK(doc.undo_depth() == 3 && !doc.redo_depth() && r.transport.packets.size() == 1);
    CHECK(snapshot(*r.host.session()) == manuscript);
}

void replacement_and_routes(Client client, Coverage& coverage) {
    for (auto path : {ap::Path::CodexDirect, ap::Path::GptImage}) {
        Rig r(client, coverage);
        r.blank();
        r.call("ink.stroke", trace());
        const auto original = snapshot(*r.host.session());
        const auto k = r.start(instruction(ap::Mode::FullRedraw,path));
        const auto& packet = r.transport.packets.back();
        CHECK(packet.alpha.size() == width*height && packet.mask.empty());
        for (int y=0;y<height;++y) for (int x=0;x<width;++x)
            CHECK(packet.alpha[std::size_t(y*width+x)] == r.host.session()->document().layers().canvas(1).alpha(x,y));
        CHECK(!r.host.receive(k,marks()));
        Outcome candidate;
        if (path == ap::Path::CodexDirect) {
            CHECK(!r.host.receive(k,solid(width,height,{1,2,3,255})));
            candidate = r.finish(k,ai::Program{k.id,k.target,program()});
            CHECK(packet.key.output == pr::Output::Tools && candidate.pixels[9*width+26].a == 0);
        } else {
            CHECK(!r.host.receive(k,solid(width-1,height,{})));
            candidate = r.finish(k,solid(width,height,{10,40,190,151}));
            CHECK(candidate.changed == width*height && candidate.pixels.front() == Pixel{2570,10280,48830,38807});
        }
        CHECK(candidate.region.left == 0 && candidate.region.right == width);
        r.call("ai.accept",candidate.approval);
        CHECK(snapshot(*r.host.session()) == original);
        check_plane(candidate,r.host.working_copy()->layer_at(1).image);
        r.call("history.undo",{},k.id);
        CHECK(r.host.working_copy()->layer_at(0).info.visible);
        r.call("history.redo",{},k.id);
        check_plane(candidate,r.host.working_copy()->layer_at(1).image);
    }

    Rig r(client, coverage);
    r.blank();
    const auto before = snapshot(*r.host.session());
    auto k = r.start(instruction(ap::Mode::FullRedraw,ap::Path::GptImage));
    auto single = solid(width,height,{});
    single.pixels.front() = {2,3,4,255};
    CHECK(r.host.receive(k,std::move(single)));
    r.run(r.make("ai.advance",Step{k.id,1}),Error::Invalid);
    k = r.start(instruction(ap::Mode::FullRedraw));
    CHECK(r.host.receive(k,ai::Program{k.id,k.target,{ai::Line{ai::Tool::Brush,2,0,{{12,7}}}}}));
    r.run(r.make("ai.advance",Step{k.id,10}),Error::Invalid);

    auto generate = instruction(ap::Mode::Generate,ap::Path::ComfyUI);
    generate.settings[{9,"count"}] = std::int64_t{5};
    const auto invalid = r.run(r.make("ai.prepare",generate),Error::Provider);
    CHECK(invalid.provider_error == pr::Error::InvalidParameter && invalid.problem_node == 9);
    generate.settings[{9,"count"}] = std::int64_t{3};
    k = r.start(generate);
    const auto& staged = r.transport.packets.back();
    CHECK(staged.workflow == "small" && staged.workflow_version == 7 && staged.alpha.empty());
    CHECK(!r.host.progress(k,30,7) && r.host.progress(k,30,9));
    CHECK(r.call("document.inspect").status.provider.node == 9);
    CHECK(r.finish(k,solid(width,height,{81,12,7,255})).approval.review);
    r.call("ai.reject",Job{k.id});
    k = r.start(instruction(ap::Mode::Generate,ap::Path::GptImage));
    CHECK(r.transport.packets.back().alpha.empty());
    CHECK(r.finish(k,solid(width,height,{17,90,0,255})).approval.review);
    r.call("ai.reject",Job{k.id});
    CHECK(snapshot(*r.host.session()) == before);
}

void endpoint_contract(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(width,height,false);
    auto ep = offline_endpoint();
    ep.models[1].parameters.push_back({"n",std::uint64_t{2},true,std::uint64_t{1},
                                      std::uint64_t{3},{},"枚"});
    ep.types[1].inputs.push_back({"paper","STRING"});
    ep.types[1].inputs.push_back({"mask","STRING",false});
    ep.workflows[0].image = pr::Port{9,"paper"};
    auto masked = ep.workflows[0];
    masked.id = "masked";
    masked.mask = pr::Port{9,"mask"};
    ep.workflows.push_back(masked);
    CHECK(r.host.bind(ep,1,r.transport));

    auto gen = instruction(ap::Mode::Generate,ap::Path::GptImage);
    r.run(r.make("ai.prepare",gen),Error::Unsupported);
    CHECK(!r.host.session()->proposals().scope(r.call("document.inspect").status.provider.key.id));
    gen.settings[{0,"n"}] = std::uint64_t{3};
    r.run(r.make("ai.prepare",gen),Error::Unsupported);
    CHECK(r.transport.packets.empty());
    gen.settings[{0,"n"}] = std::uint64_t{1};
    const auto key = r.prepare(gen)->provider.key;
    r.call("ai.cancel",Job{key.id});
    CHECK(r.transport.packets.empty() && r.transport.stops.empty());

    r.call("ink.stroke",trace());
    r.call("layer.new");
    const auto source = snapshot(*r.host.session());
    for (bool use_mask : {false,true}) {
        auto request = instruction(use_mask ? ap::Mode::PartialEdit : ap::Mode::FullRedraw,ap::Path::ComfyUI);
        if (use_mask) {
            request.context.scope = ap::Scope::Mask;
            request.context.mask.assign(21*11,0);
            request.context.mask[1] = 255;
            r.run(r.make("ai.prepare",request),Error::Provider); // preset has no mask input
            request.workflow = "masked";
        }
        const auto k = r.start(request);
        const auto& p = r.transport.packets.back();
        CHECK(p.key.target.layer == 2 && p.key.output == pr::Output::Image && p.workflow == request.workflow);
        CHECK(std::ranges::all_of(p.alpha,[](auto a){return !a;}));
        CHECK(p.alpha.size() == (use_mask ? 21*11 : width*height) && p.mask == request.context.mask);
        const auto review = r.finish(k,solid(use_mask ? 21 : width,use_mask ? 11 : height,{88,3,4,255}));
        CHECK(review.changed == (use_mask ? 1 : width*height));
        r.call("ai.reject",Job{k.id});
    }
    CHECK(snapshot(*r.host.session()) == source && r.transport.packets.size() == 2);
    ep.image_tool = pr::Availability::Unknown;
    CHECK(r.host.bind(ep,2,r.transport));
    r.run(r.make("ai.prepare",gen),Error::Invalid);
    CHECK(!r.host.bind(ep,1,r.transport));
    CHECK(r.transport.packets.size() == 2);
}

// Exercise the full host matrix against real prompt, provider and session
// validation. Only the queue is replaced. No network connection is opened.
void route_matrix(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(5,5,false);
    auto endpoint = offline_endpoint();
    endpoint.types.back().inputs.push_back({"image","STRING",false});
    endpoint.types.back().inputs.push_back({"selection","STRING",false});
    auto edit = endpoint.workflows.front();
    edit.id = "paper";
    edit.image = pr::Port{9,"image"};
    endpoint.workflows.push_back(edit);
    edit.id = "cut";
    edit.mask = pr::Port{9,"selection"};
    endpoint.workflows.push_back(edit);
    CHECK(r.host.bind(endpoint,1,r.transport));
    r.call("ink.stroke",StrokeBatch{5,0,false,{{2,2,32769}}});
    const auto source = snapshot(*r.host.session());
    using M = ap::Mode;
    using P = ap::Path;
    using S = ap::Scope;
    std::size_t sent{};
    for (auto mode : {M::Consult,M::Redline,M::PartialEdit,M::FullRedraw,M::Collaborate,M::Generate})
    for (auto path : {P::CodexDirect,P::GptImage,P::ComfyUI})
    for (auto scope : {S::SelectedLayer,S::TextOnly,S::Rectangle,S::Mask}) {
        const bool direct = path == P::CodexDirect;
        const bool valid =
            (direct && mode == M::Consult && scope != S::Mask) ||
            (direct && (mode == M::Redline || mode == M::Collaborate) &&
                       (scope == S::SelectedLayer || scope == S::Rectangle)) ||
            (mode == M::PartialEdit && (scope == S::Mask || scope == S::Rectangle)) ||
            (mode == M::FullRedraw && scope == S::SelectedLayer) ||
            (!direct && mode == M::Generate && scope == S::TextOnly);
        auto d = instruction(mode,path);
        d.context = {};
        d.context.scope = scope;
        if (scope == S::Mask || scope == S::Rectangle) d.context.region = {1,1,4,4};
        if (scope == S::Mask) d.context.mask = {0,1,2,3,127,128,253,254,255};
        if (path == P::ComfyUI && mode != M::Generate) d.workflow = scope == S::Mask ? "cut" : "paper";
        const auto call = r.make("ai.prepare",d);
        const auto result = coverage.invoke(r.host,client,r.permit,call);
        CHECK(bool(result) == valid && r.transport.packets.size() == sent);
        if (!valid) {
            CHECK(!result.confirmation && !result.status.request);
            continue;
        }
        CHECK(result.confirmation);
        const auto& review = *result.confirmation;
        const auto k = review.provider.key;
        r.permit.send = k;
        const auto send = r.make("ai.send",Rig::consent(review));
        r.run(send);
        CHECK(r.run(send).replayed && r.transport.packets.size() == ++sent);
        const auto& packet = r.transport.packets.back();
        CHECK(packet.key == k && packet.json == review.provider.json && packet.mask == d.context.mask);
        CHECK(packet.alpha.size() == (scope == S::TextOnly ? 0 : scope == S::SelectedLayer ? 25 : 9));
        for (std::size_t i = 0; i < packet.alpha.size(); ++i) {
            const auto weight = scope == S::Mask ? d.context.mask[i] : 255u;
            CHECK(packet.alpha[i] == (32769u*weight+127u)/255u);
        }
        r.call("ai.cancel",Job{k.id});
        CHECK(snapshot(*r.host.session()) == source);
    }
    CHECK(sent == 18 && r.transport.stops.size() == sent);
}

void takeover_and_history(Client client, Coverage& coverage) {
    Rig r(client, coverage);
    r.blank();
    const auto start = snapshot(*r.host.session());
    auto& host = r.host;
    const auto& live = *host.session();
    CHECK(host.pen({Event::Begin,3,{10,7,48000,true}},{1}).verdict == Verdict::Ready);
    CHECK(host.pen({Event::End,3,{}},{}).committed);
    const auto manual = snapshot(live);
    const auto k = r.start(instruction(ap::Mode::Collaborate));
    CHECK(host.pointer(packet(live,Action::Down,3,0)));
    const auto focus = live.workspace().focus();
    CHECK(host.receive(k,collaboration()));
    CHECK(live.workspace().owner() == 13 && live.workspace().focus() == focus);
    r.run(r.make("ai.advance",Step{k.id,10}),Error::Busy);
    r.run(r.make("history.undo"),Error::Busy);
    CHECK(host.pointer(packet(live,Action::Update,5,400)));
    CHECK(host.capture_lost() && snapshot(live) == manual);
    CHECK(r.call("ai.advance",Step{k.id,10}).status.can_compare);
    auto review = r.call("ai.compare",Compare{k.id});
    CHECK(review.approval.destination == Surface::Manuscript && review.changed > 0);
    CHECK(host.pointer(packet(live,Action::Down,5,0)));
    r.run(r.make("ai.accept",review.approval),Error::Busy);
    CHECK(host.pointer(packet(live,Action::Cancel,5,0)));
    r.run(r.make("ai.accept",review.approval),Error::WrongPhase);
    review = r.call("ai.compare",Compare{k.id});
    const auto cmd = r.make("ai.accept",review.approval);
    const auto accepted = r.run(cmd);
    CHECK(r.run(cmd).replayed);
    CHECK(!host.working_copy() && r.target().layer == k.target.layer);
    CHECK(accepted.status.undo == 2 && accepted.status.layers == 2 && accepted.added == 2);
    CHECK(r.call("document.preview",Thumbnail{}).pixels == review.pixels);
    const auto adopted = snapshot(live);
    r.call("layer.select",LayerChoice{accepted.added});
    CHECK(host.pen({Event::Begin,4,{26,10,60000,true}}).verdict == Verdict::Ready);
    CHECK(host.pen({Event::End,4,{}}).committed);
    const auto final = snapshot(live);
    CHECK(final.undo == 3 && final.pixels != adopted.pixels);
    for (const auto* expected : {&adopted,&manual,&start}) {
        const auto revision = r.target().revision;
        r.call("history.undo");
        CHECK(r.target().revision == revision+1 && snapshot(live).pixels == expected->pixels);
    }
    for (const auto* expected : {&manual,&adopted,&final}) {
        const auto revision = r.target().revision;
        r.call("history.redo");
        CHECK(r.target().revision == revision+1 && snapshot(live).pixels == expected->pixels);
    }
    CHECK(live.document().undo_depth() == 3 && live.document().redo_depth() == 0);
}

std::vector<Pixel> local_overlay_handoff(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(width,height,false);
    auto& h = r.host;
    const auto& s = *h.session();
    const auto blank = snapshot(s);
    CHECK(h.pen({Event::Begin,2,{8,7,50000,true}}).verdict == Verdict::Ready);
    CHECK(h.pen({Event::End,2,{}}).committed);
    const auto inked = snapshot(s);
    const Bounds region{3,3,25,10};
    Overlay plan{region,collaboration(),std::vector<std::uint8_t>(22*7,255)};
    r.permit.owner = 53;
    r.permit.region = region;
    auto bad = plan;
    bad.mask[3*22+17] = 0; // edge of the last brush disk
    r.run(r.make("ai.overlay",bad),Error::Invalid);
    bad.mask[3*22+17] = 127;
    r.run(r.make("ai.overlay",bad),Error::Unsupported);
    bad = plan;
    ++bad.region->right;
    r.run(r.make("ai.overlay",bad),Error::Denied);
    bad = plan;
    bad.drawing.operations.back().dab.x += 2; // partial erasure
    r.run(r.make("ai.overlay",bad),Error::Invalid);
    CHECK(snapshot(s) == inked);
    const auto rejected = r.call("ai.overlay",plan);
    CHECK(rejected.status.can_compare);
    r.call("ai.reject",Job{rejected.status.request});
    CHECK(snapshot(s) == inked);
    const auto batch = r.make("ai.overlay",plan);
    const auto proposal = r.run(batch);
    CHECK(r.run(batch).replayed && proposal.status.can_compare);
    auto changed = batch;
    ++std::get<Overlay>(changed.arguments).drawing.operations[1].dab.alpha;
    r.run(changed,Error::Sequence);
    const auto id = proposal.status.request;
    r.run(r.make("ai.pause",Job{id}),Error::WrongPhase);
    const auto small = r.call("ai.compare",Compare{id,View::Proposal,true,2});
    CHECK(small.width == 11 && !small.approval.review);
    const auto view = r.call("ai.compare",Compare{id});
    CHECK(view.approval.destination == Surface::Manuscript && view.changed == 13);
    CHECK(h.pen({Event::Begin,3,{1,1,0,true}}).verdict == Verdict::Ready);
    r.run(r.make("ai.accept",view.approval),Error::Busy);
    CHECK(h.pen({Event::Cancel,3,{}}).verdict == Verdict::Ready);
    r.run(r.make("ai.accept",view.approval),Error::WrongPhase);
    const auto review = r.call("ai.compare",Compare{id});
    const auto decision = r.make("ai.accept",review.approval);
    auto limited = r.permit;
    ++limited.region->left;
    CHECK(coverage.invoke(h,Client::Gui,limited,decision).error == Error::Denied);
    limited = r.permit;
    ++limited.owner;
    CHECK(coverage.invoke(h,Client::Mcp,limited,decision).error == Error::Denied);
    CHECK(snapshot(s) == inked);
    const auto accepted = coverage.invoke(h,Client::Gui,r.permit,decision);
    CHECK(accepted && !accepted.replayed && accepted.status.undo == 2 && accepted.changed == 13);
    CHECK(accepted.acknowledgement->target == r.target() && accepted.acknowledgement->request == id);
    CHECK(r.run(decision).replayed);
    CHECK(!h.working_copy() && r.call("document.preview",Thumbnail{1,region}).pixels == review.pixels);
    const auto combined = snapshot(s);
    r.permit.region.reset();
    r.call("layer.select",LayerChoice{accepted.added});
    CHECK(h.pen({Event::Begin,8,{25,9,33000,true}}).verdict == Verdict::Ready);
    CHECK(h.pen({Event::End,8,{}}).committed);
    const auto revised = snapshot(s);
    CHECK(revised.undo == 3 && revised.pixels != combined.pixels);
    for (const auto* prior : {&combined,&inked,&blank}) {
        r.call("history.undo");
        CHECK(snapshot(s).pixels == prior->pixels);
    }
    for (const auto* next : {&inked,&combined,&revised}) {
        r.call("history.redo");
        CHECK(snapshot(s).pixels == next->pixels);
    }
    CHECK(r.transport.packets.empty() && s.document().undo_depth() == 3);
    return r.call("document.preview",Thumbnail{}).pixels;
}

void contact_and_delivery(Client client,Coverage& coverage) {
    for (int gap=0;gap<3;++gap) for (int arrival=0;arrival<2;++arrival) for (bool release : {false,true}) {
        Rig r(client,coverage);
        r.blank();
        const auto& s = *r.host.session();
        const auto initial = snapshot(s);
        const auto k = r.start(instruction(ap::Mode::FullRedraw,ap::Path::GptImage));
        auto deliver = [&] {
            const auto before = snapshot(s);
            const auto focus = s.workspace().focus();
            CHECK(r.host.receive(k,solid(width,height,{8,13,20,255})));
            CHECK(!r.host.working_copy() && s.workspace().focus() == focus && s.workspace().owner() == 13);
            r.run(r.make("ai.advance",Step{k.id,1}),Error::Busy);
            r.run(r.make("ai.accept",Adopt{k.id,1,Surface::WorkingCopy}),Error::Busy);
            r.run(r.make("history.undo"),Error::Busy);
            CHECK(snapshot(s) == before);
        };
        CHECK(r.host.pointer(packet(s,Action::Down,5,0)));
        if (!arrival) deliver();
        CHECK(r.host.pointer(packet(s,Action::Update,5,512)));
        auto middle = packet(s,Action::Update,15,0);
        if (gap == 1) middle.pressure.reset();
        if (gap == 2) ++middle.pointer;
        CHECK(r.host.pointer(middle).has_value() == (gap != 2));
        if (arrival) deliver();
        CHECK(r.host.pointer(packet(s,Action::Update,25,512)));
        const auto& canvas = s.document().layers().canvas(1);
        CHECK(canvas.alpha(15,7) == (gap == 2 ? 32768 : 0));
        CHECK(r.host.pointer(packet(s,release ? Action::Up : Action::Cancel,25,0)).value().committed == release);
        if (release) {
            CHECK(s.document().undo_depth() == 1 && r.target().revision == 1);
            r.run(r.make("ai.advance",Step{k.id,1}),Error::Stale);
            auto reject = r.make("ai.reject",Job{k.id});
            reject.target = k.target;
            r.run(reject);
            r.call("history.undo");
            CHECK(snapshot(s).pixels == initial.pixels);
        } else {
            CHECK(snapshot(s) == initial && r.call("ai.advance",Step{k.id,1}).status.can_compare);
            CHECK(r.call("ai.compare",Compare{k.id}).approval.review);
            r.call("ai.reject",Job{k.id});
            CHECK(snapshot(s) == initial);
        }
    }
}

void scope_and_stale(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank();
    const auto before = snapshot(*r.host.session());
    auto d = instruction(ap::Mode::PartialEdit);
    auto k = r.start(d);
    CHECK(r.host.receive(k,ai::Program{k.id,k.target,{ai::Line{ai::Tool::Brush,1,1,{{4,7},{10,7}}}}}));
    r.run(r.make("ai.advance",Step{k.id,20}),Error::Invalid);
    CHECK(snapshot(*r.host.session()) == before);
    k = r.start(d);
    const auto comparison = r.finish(k,ai::Program{k.id,k.target,
        {ai::Line{ai::Tool::Brush,1,1,{{5,7},{10,7}}}}});
    CHECK(comparison.damage.left == 4 && comparison.approval.review);
    const auto target = r.target();
    CHECK(r.host.pen({Event::Begin,32,{1,2,0,true}}).verdict == Verdict::Ready);
    CHECK(r.host.pen({Event::Cancel,32,{}}).verdict == Verdict::Ready);
    r.run(r.make("ai.accept",comparison.approval),Error::WrongPhase);
    const auto valid = r.call("ai.compare",Compare{k.id}).approval;
    r.call("ink.stroke",trace());
    const auto changed = snapshot(*r.host.session());
    r.run(r.make("ai.accept",valid),Error::Stale);
    CHECK(snapshot(*r.host.session()) == changed && !r.host.working_copy());
    r.call("history.undo");
    CHECK(snapshot(*r.host.session()).pixels == before.pixels);
    r.run(r.make("ai.accept",valid),Error::Stale);
    auto cancel = r.make("ai.cancel",Job{k.id});
    cancel.target = target;
    r.run(cancel);
    CHECK(r.host.session()->document().redo_depth() == 1);
    d.context.scope = ap::Scope::Mask;
    d.context.mask.assign(21*11,255);
    d.context.mask[5*21+5] = 0;
    k = r.start(d);
    CHECK(r.host.receive(k,marks()));
    r.run(r.make("ai.advance", Step{k.id,1}),Error::Invalid);
    CHECK(snapshot(*r.host.session()).pixels == before.pixels);
    k = r.start(instruction(ap::Mode::Redline));
    CHECK(r.host.receive(k,ai::Program{k.id,k.target,program()}));
    r.run(r.make("ai.advance",Step{k.id,20}),Error::Invalid);
    k = r.start(instruction(ap::Mode::Redline));
    auto disconnected = annotation(k);
    auto& points = std::get<ai::Line>(disconnected.commands[0]).points;
    points.insert(points.begin()+1,{10,7,0});
    CHECK(r.host.receive(k,std::move(disconnected)));
    r.run(r.make("ai.advance",Step{k.id,20}),Error::Invalid);
    CHECK(snapshot(*r.host.session()).pixels == before.pixels);
}

void lost_ack_and_recovery(Client client,Coverage& coverage) {
    Rig r(client,coverage);
    r.blank();
    const auto initial = snapshot(*r.host.session());
    const auto d = instruction(ap::Mode::Consult);
    auto review = r.prepare(d);
    auto k = review->provider.key;
    r.transport.failure = pr::Failure::Unknown;
    const auto send = r.make("ai.send",Rig::consent(*review));
    const auto lost = r.run(send,Error::Uncertain);
    CHECK(lost.status.provider.needs_reconciliation() && r.transport.packets.size() == 1);
    CHECK(lost.status.last_sequence == send.sequence);
    r.run(send,Error::Uncertain);
    r.run(r.make("ai.prepare",d),Error::Uncertain);
    CHECK(!r.host.bind(offline_endpoint(),2,r.transport) && !r.host.receive(k,integration::Advice{"遅着"}));
    CHECK(snapshot(*r.host.session()) == initial);
    r.call("ink.stroke",trace());
    auto forged = k;
    ++forged.id;
    CHECK(!r.host.reconcile(forged,pr::Receipt::Stopped));
    CHECK(r.host.reconcile(k,pr::Receipt::NotAccepted));
    CHECK(!r.host.reconcile(k,pr::Receipt::NotAccepted));
    CHECK(r.transport.packets.size() == 1);
    r.transport.failure = pr::Failure::None;
    const auto fresh = r.start(d);
    CHECK(fresh.id != k.id && !r.host.fail(k,pr::Failure::Offline));
    r.transport.stopped = false;
    const auto stopped = r.call("ai.cancel",Job{fresh.id});
    CHECK(stopped.status.provider.needs_reconciliation());
    CHECK(r.transport.stops.size() == 1 && r.transport.stops.front() == fresh);
    CHECK(!r.host.receive(fresh,integration::Advice{"遅着"}));
    r.run(r.make("ai.prepare",d),Error::Uncertain);
    CHECK(r.host.reconcile(fresh,pr::Receipt::Stopped));
    const auto third = r.start(d);
    CHECK(r.host.fail(third,pr::Failure::Offline));
    CHECK(!r.host.receive(third,integration::Advice{"不採用"}));
    const auto last = r.start(d);
    CHECK(r.finish(last,integration::Advice{"再開"}).answer == "再開");
    r.call("ai.reject",Job{last.id});
    CHECK(r.transport.packets.size() == 4 && r.host.session()->document().undo_depth() == 1);
}

void native_cancellation(Client client, Coverage& coverage) {
    Session s(72,width,height);
    Offline t;
    Controller host(s);
    const auto target = s.document().target();
    Permit p{72,true,true,true,true,2048,{},"test-desk",false,false};
    CHECK(host.bind(offline_endpoint(),1,t));
    const auto prepare = [&](std::uint64_t seq) {
        return coverage.invoke(host,client,p,{"ai.prepare",target,seq,instruction(ap::Mode::Consult)});
    };
    const auto ask = prepare(1);
    CHECK(ask && ask.confirmation);
    p.send = ask.confirmation->provider.key;
    CHECK(coverage.invoke(host,client,p,{"ai.send",target,2,Rig::consent(*ask.confirmation)}));
    CHECK(s.cancel(p.send.id));
    CHECK(coverage.invoke(host,client,p,{"document.inspect",target,0}));
    CHECK(t.stops.empty());
    const auto other = s.prepare({target,integration::Kind::Advice,"private","local",{}});
    CHECK(other && other != p.send.id);
    CHECK(!host.receive(p.send, integration::Advice{"遅延"}));
    CHECK(prepare(3).error == Error::Busy);
    CHECK(s.proposals().scope(other) && s.cancel(other));
    CHECK(prepare(4));
    CHECK(t.stops.size() == 1 && t.stops[0] == p.send);
    coverage.record(t);
}

void dispatch_contract(Client client, Coverage& coverage) {
    Rig r(client,coverage);
    r.blank(width,height,false);
    const auto unchanged = snapshot(*r.host.session());
    r.permit.send.id = 1;
    for (const auto& spec : operations()) {
        auto c = r.make(spec.name);
        if (!spec.argument_index) c.arguments = Paper{1,1};
        const auto invalid = r.run(c,Error::Invalid);
        CHECK(!invalid.acknowledgement && invalid.status.last_sequence == 1);
        ++c.version;
        r.run(c,Error::Unsupported);
        r.permit.read = false;
        auto denied = r.run(c,Error::Denied);
        CHECK(!denied.status.target.document && !denied.acknowledgement && denied.pixels.empty());
        r.permit.read = true;
        CHECK(snapshot(*r.host.session()) == unchanged);
    }
}

// The queue may fail after taking ownership of a packet. While inside the
// callback, no other operation may mutate the controller or take a preview.
void queue_interruption(Client client, Coverage& coverage) {
    struct Interrupted : pr::Transport {
        Controller* host{};
        Coverage* counts{};
        Permit permit;
        int attempts{};
        bool blocked{};
        pr::Failure submit(pr::Packet packet) override {
            ++attempts;
            counts->record(packet);
            const auto request = packet.key;
            const auto other = counts->invoke(*host,Client::Cli,permit,{"ink.stroke",request.target,50,trace()});
            blocked = other.error == Error::Busy && !other.status.target.document &&
                !host->receive(request,integration::Advice{"未確定"}) && !host->progress(request,5) &&
                !host->fail(request,pr::Failure::Offline);
            throw std::runtime_error("queue interrupted");
        }
        bool cancel(pr::Key) override { return false; }
    } queue;
    Session session(90,width,height);
    Controller host(session);
    queue.host = &host;
    queue.counts = &coverage;
    queue.permit = Permit{90,true,true,true,true,4096,{},"test-desk",true,true};
    CHECK(host.bind(offline_endpoint(),1,queue));
    const auto target = session.document().target();
    const auto before = snapshot(session);
    const auto draft = coverage.invoke(host,client,queue.permit,
        {"ai.prepare",target,1,instruction(ap::Mode::Consult)});
    CHECK(draft.confirmation);
    queue.permit.send = draft.confirmation->provider.key;
    const Call send{"ai.send",target,2,Rig::consent(*draft.confirmation)};
    for (int i = 0; i < 2; ++i) {
        const auto result = coverage.invoke(host,client,queue.permit,send);
        CHECK(result.error == Error::Uncertain && result.status.last_sequence == 2);
        CHECK(result.status.provider.needs_reconciliation() && !result.acknowledgement);
    }
    CHECK(queue.blocked && queue.attempts == 1 && snapshot(session) == before);
    CHECK(host.reconcile(queue.permit.send,pr::Receipt::Finished));
    CHECK(coverage.invoke(host,client,queue.permit,send).error == Error::Sequence);
    CHECK(queue.attempts == 1 && snapshot(session) == before);
}

// A small argv fixture, not the distribution's CLI or an MCP server. It
// drives real document operations by their public names and emits one result
// per command. The mcp and gui choices call their in-process adapters.
int dispatch_fixture(Client client, std::span<const std::string_view> args, std::ostream& output) {
    Coverage stats;
    Rig r(client, stats);
    Target target{r.permit.document,0,0};
    std::uint64_t sequence{};
    RequestId request{};
    Adopt approval;
    const auto word = [&]() -> std::string_view {
        if (args.empty()) throw std::invalid_argument("missing argument");
        const std::string_view value = args.front();
        args = args.subspan(1);
        return value;
    };
    const auto number = [&]() {
        const auto token = word();
        int value{};
        const auto end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::invalid_argument("invalid number");
        return value;
    };
    while (!args.empty()) {
        const auto& spec = operation(word());
        Arguments params;
        switch (spec.id) {
        case Op::New: params = Paper{number(),number()}; break;
        case Op::Preview: params = Thumbnail{number()}; break;
        case Op::Lock: case Op::Visible: {
            auto flag = number();
            if (flag != 0 && flag != 1) throw std::invalid_argument("flag");
            params = LayerFlag{flag == 1};
            break;
        }
        case Op::Opacity: params = LayerOpacity{number()}; break;
        case Op::Select: {
            const auto layer = number();
            if (layer < 1) throw std::invalid_argument("layer");
            params = LayerChoice{static_cast<LayerId>(layer)};
            break;
        }
        case Op::Stroke: {
            const auto tool = word();
            if (tool != "brush" && tool != "erase") throw std::invalid_argument("tool");
            StrokeBatch batch{number(),number(),tool == "erase",{}};
            const auto count = number();
            if (count < 1 || count > static_cast<int>(ai::Limits::points)) throw std::invalid_argument("count");
            for (int i=0;i<count;++i) batch.points.push_back({number(),number(),number()});
            params = std::move(batch);
            break;
        }
        case Op::Overlay: {
            const auto count = number();
            if (count < 1 || count > static_cast<int>(core::Proposal::max_dabs))
                throw std::invalid_argument("count");
            Overlay batch;
            auto& ops = batch.drawing.operations;
            ops.push_back({Tool::NewLayer,{}});
            for (int i = 0; i < count; ++i)
                ops.push_back({Tool::Brush,{number(),number(),number(),number()}});
            params = std::move(batch);
            break;
        }
        case Op::Compare: {
            const auto name = word();
            if (name != "Original" && name != "Proposal" && name != "Difference")
                throw std::invalid_argument("view");
            const auto view = name == "Original" ? View::Original :
                              name == "Proposal" ? View::Proposal : View::Difference;
            params = Compare{request,view,true,number()};
            break;
        }
        case Op::Accept: params = approval; break;
        case Op::Reject: case Op::Hide: case Op::Cancel: params = Job{request}; break;
        case Op::NewLayer: case Op::Inspect: case Op::Undo: case Op::Redo: break;
        default: throw std::invalid_argument("not an argv fixture operation");
        }
        // The test client learns IDs and revisions solely from results.
        const auto result = stats.invoke(r.host,client,r.permit,
            {spec.name,target,spec.sequenced ? sequence+1 : 0,std::move(params),0,spec.version});
        const auto& s = result.status;
        const auto& b = result.damage;
        target = s.target;
        sequence = s.last_sequence;
        request = s.request;
        if (spec.id == Op::Compare) approval = result.approval;
        output << R"({"operation":")" << spec.name << R"(","error":")" << problem(result.error).code
                  << R"(","target":[)" << s.target.document << ',' << s.target.revision << ',' << s.target.layer
                  << R"(],"layers":)" << s.layers << R"(,"undo":)" << s.undo << R"(,"redo":)" << s.redo
                  << R"(,"sequence":)" << sequence << R"(,"added":)" << result.added
                  << R"(,"changed":)" << result.changed << R"(,"review":)" << result.approval.review
                  << R"(,"damage":[)" << b.left << ',' << b.top << ',' << b.right << ',' << b.bottom
                  << R"(],"size":[)" << result.width << ',' << result.height << R"(],"gray16":[)";
        for (std::size_t i=0;i<result.pixels.size();++i)
            output << (i ? "," : "") << result.pixels[i].r;
        output << "]}\n";
        if (!result) return 2;
    }
    CHECK(r.transport.packets.empty());
    return 0;
}

void argv_parity() {
    constexpr std::string_view commands[]{
        "document.new","32","24","document.inspect",
        "ink.stroke","brush","2","1","2","4","4","32000","18","9","65535","document.preview","2",
        "ai.overlay","1","8","5","2","45000","ai.compare","Difference","2",
        "ai.compare","Proposal","1","ai.accept","layer.select","2",
        "ink.stroke","erase","1","1","1","8","5","65535",
        "history.undo","history.redo","document.preview","1"};
    std::string expected;
    for (auto client : clients) {
        std::ostringstream output;
        CHECK(dispatch_fixture(client,commands,output) == 0);
        const auto lines = output.str();
        CHECK(std::ranges::count(lines,'\n') == 13);
        CHECK(lines.rfind(R"("target":[71,6,2],"layers":2,"undo":3,"redo":0)") != std::string::npos);
        if (!expected.empty()) CHECK(lines == expected);
        expected = lines;
        std::ostringstream rejected;
        constexpr std::string_view bad[]{"document.new","32","24","ink.stroke","brush","1","0",
                                         "1","0","0","-1","history.undo"};
        CHECK(dispatch_fixture(client,bad,rejected) == 2);
        CHECK(rejected.str().find(R"("error":"invalid","target":[71,0,1])") != std::string::npos);
        CHECK(rejected.str().find("history.undo") == std::string::npos);
    }
}

void inventory_contract() {
    const auto json = inventory_json();
    std::set<std::string_view> names;
    std::set<Op> ids;
    CHECK(operations().size() == 26);
    CHECK(!find_operation("ai.unknown"));
    for (const auto& spec : operations()) {
        CHECK(spec.version == 1 && !spec.description.empty() && !spec.example.empty());
        CHECK(names.emplace(spec.name).second && ids.emplace(spec.id).second);
        CHECK(json.find(std::string("\"name\":\"") + std::string(spec.name) + "\"") != std::string::npos);
        CHECK(json.find(spec.example) != std::string::npos);
        CHECK(spec.argument_index < std::variant_size_v<Arguments>);
        CHECK(find_operation(spec.name) == &spec);
        const auto only = inventory_json({.name=spec.name});
        CHECK(only.find(R"("page":{"total":1,"offset":0,"count":1})") != std::string::npos);
        CHECK(only.find(spec.example) != std::string::npos);
    }
    CHECK(inventory_json({"ai.",1,2}).find(R"("offset":1,"count":2)") != std::string::npos);
    CHECK(inventory_json({"白紙"}).find(R"("name":"document.new")") != std::string::npos);
    CHECK(inventory_json({"unknown-operation"}).ends_with(R"("operations":[]})"));
    CHECK(inventory_json({{},std::numeric_limits<std::size_t>::max(),1}).ends_with(R"("operations":[]})"));
    for (int i=1;i<=static_cast<int>(Error::NoChange);++i) {
        const auto problem_info = problem(static_cast<Error>(i));
        CHECK(!problem_info.recovery.empty() && json.find(problem_info.code) != std::string::npos);
    }
}

int connected_cases(int argc, char** argv) {
    if ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--inventory") {
        std::cout << inventory_json({argc == 3 ? argv[2] : ""}) << '\n';
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--describe") {
        if (!find_operation(argv[2])) return 2;
        std::cout << inventory_json({.name=argv[2]}) << '\n';
        return 0;
    }
    constexpr std::array<std::string_view,3> client_names{"gui","cli","mcp"};
    std::optional<Client> filter;
    if (argc > 1) {
        if (argc < 3) throw std::invalid_argument("expected --inventory, --case or --dispatch");
        const auto it = std::ranges::find(client_names, std::string_view(argv[2]));
        if (it == client_names.end()) throw std::invalid_argument("expected gui, cli or mcp");
        filter = clients[static_cast<std::size_t>(it-client_names.begin())];
        if (argc > 3 && std::string_view(argv[1]) == "--dispatch") {
            const std::vector<std::string_view> args(argv+3,argv+argc);
            return dispatch_fixture(*filter,args,std::cout);
        }
        if (argc != 3 || std::string_view(argv[1]) != "--case")
            throw std::invalid_argument("invalid arguments");
    }
    inventory_contract();
    if (!filter) argv_parity();
    std::optional<State> expected;
    std::optional<std::vector<Pixel>> expected_program;
    std::optional<std::vector<Pixel>> expected_overlay;
    for (const auto client : clients) {
        if (filter && client != *filter) continue;
        Coverage coverage;
        const auto state = blank_parity(client, coverage);
        if (expected) CHECK(*expected == state);
        expected = state;
        authority_and_retries(client, coverage);
        dispatch_contract(client,coverage);
        queue_interruption(client,coverage);
        receipt_after_takeover(client,coverage);
        scoped_layers(client,coverage);
        retry_deadlines(client, coverage);
        large_sheet(client, coverage);
        freeform_and_consent(client, coverage);
        redline_and_copy(client, coverage);
        native_cancellation(client,coverage);
        const auto executed = local_and_injected_commands(client, coverage);
        if (expected_program) CHECK(*expected_program == executed);
        expected_program = executed;
        masked_replacement(client, coverage);
        revise_color_layer(client,coverage);
        replacement_and_routes(client, coverage);
        endpoint_contract(client, coverage);
        route_matrix(client,coverage);
        takeover_and_history(client, coverage);
        const auto revised = local_overlay_handoff(client,coverage);
        if (expected_overlay) CHECK(*expected_overlay == revised);
        expected_overlay = revised;
        contact_and_delivery(client, coverage);
        scope_and_stale(client, coverage);
        lost_ack_and_recovery(client, coverage);
        CHECK(coverage.executed.size() == operations().size());
        std::cout << "aihost " << client_names[static_cast<std::size_t>(client)]
                  << " adapter: " << coverage.executed.size() << " operations, "
                  << "gui/cli/mcp calls " << coverage.calls[0] << '/' << coverage.calls[1] << '/' << coverage.calls[2]
                  << ", " << coverage.packets << " offline packets, "
                  << coverage.bytes << " payload bytes\n";
    }
    return 0;
}
} // namespace
