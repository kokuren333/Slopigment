// SPDX-License-Identifier: Apache-2.0
#include "product/generation/chroma/test.hpp"
#include <array>
#include <climits>
#include <iostream>
#include <limits>

namespace slopigment::studio::chroma_test {
namespace {

void placement() {
    Session s(1, 67, 66);
    const auto& doc = s.document();
    const auto& layers = doc.layers();
    dot(s, 63, 63, 39001);
    const auto before = doc.target();
    const auto ink = raw(doc, before.layer);
    CHECK(!has_color(doc) && doc.snapshot());
    Placement p{before, 62, 62, {4, 3, std::vector<std::uint8_t>(48, 0)}};
    p.image.rgba[0] = 255; // RGB beneath zero alpha must not leak
    p.image.rgba[20] = 255;
    p.image.rgba[23] = 128;
    p.image.rgba[42] = 255;
    p.image.rgba[43] = 1;
    const auto r = accept(s, p);
    CHECK(r.verdict == Verdict::Ready && r.committed && same(r.damage, {63, 63, 65, 65}));
    p.image.rgba.assign(48, 255);
    const auto id = *doc.undo_layer();
    CHECK(id != before.layer && layers.layer_count() == 3 && layers.layer_at(2).id == id);
    CHECK(doc.target() == Target{1, 2, before.layer} && s.workspace().target() == doc.target());
    CHECK(layers.layer_at(2).visible && layers.layer_at(2).opacity == 65535 && !doc.locked(id));
    CHECK(doc.undo_depth() == 2 && !doc.redo_depth() && has_color(doc));
    CHECK(raw(doc, before.layer) == ink && layers.canvas(before.layer).alpha(63, 63) == 39001);
    CHECK(layers.layer_at(0).id == 0 && layers.layer_at(0).visible && layers.layer_at(0).opacity == 65535);
    CHECK(layer_pixel(doc, 0, 63, 63) == white && composite(doc, 0, 0) == white);
    CHECK(s.select_layer(doc.target(), 0) == Verdict::Invalid);
    CHECK(doc.layer_pixels(id).color_tile_count() == 2);
    CHECK(layer_pixel(doc, id, 62, 62) == Rgba16{});
    CHECK(layer_pixel(doc, id, 63, 63) == Rgba16{32896, 0, 0, 32896});
    CHECK(layer_pixel(doc, id, 64, 64) == Rgba16{0, 0, 257, 257});
    CHECK(composite(doc, 63, 63) == over({32896, 0, 0, 32896}, over({0, 0, 0, 39001}, white)));
    const auto fringe = over(ink[64 * 67 + 64], white);
    CHECK(composite(doc, 64, 64) == over({0, 0, 257, 257}, fringe));
    CHECK(composite(doc, INT_MIN, 2) == Rgba16{} && layer_pixel(doc, id, 67, 1) == Rgba16{});
    CHECK(layer_pixel(doc, 0, -1, 0) == Rgba16{});
    CHECK(rejects([&] { (void)layer_pixel(doc, 999, 0, 0); }));
    CHECK(rejects([&] { (void)doc.snapshot(); }));
    CHECK(rejects([&] { (void)layers.clone(); }));
    CHECK(rejects([&] { (void)layers.canvas(id); }));
    CHECK(rejects([&] { (void)layers.sample_gray(1, 1); }));

    select(s, id);
    const auto original = raw(doc, id);
    CHECK(s.set_locked(doc.target(), true) == Verdict::Ready);
    refused(s.undo());
    refused(accept(s, {doc.target(), 0, 0, {1, 1, {1, 2, 3, 4}}}));
    CHECK(s.set_locked(doc.target(), false) == Verdict::Ready);
    CHECK(s.set_opacity(doc.target(), 19003) == Verdict::Ready);
    CHECK(composite(doc, 64, 64) == over({0, 0, 257, 257}, fringe, 19003));
    CHECK(s.set_visible(doc.target(), false) == Verdict::Ready);
    CHECK(composite(doc, 64, 64) == fringe && raw(doc, id) == original && has_color(doc));
    CHECK(rejects([&] { (void)doc.snapshot(); }));
    refused(s.undo());
    CHECK(s.set_visible(doc.target(), true) == Verdict::Ready);
    const auto back = s.undo();
    CHECK(back.committed && same(back.damage, r.damage) && doc.target().layer == before.layer);
    CHECK(!has_color(doc) && doc.snapshot() && raw(doc, before.layer) == ink && doc.redo_depth() == 1);
    const auto again = s.redo();
    CHECK(again.committed && same(again.damage, r.damage) && doc.target().layer == before.layer);
    const auto fresh = *doc.undo_layer();
    CHECK(fresh > id && layers.layer_at(2).opacity == 19003 && raw(doc, fresh) == original);
    CHECK(s.select_layer(doc.target(), id) == Verdict::Invalid);
    refused(accept(s, p), Verdict::Stale);
}

void admission() {
    Session s(12, 3, 2);
    const auto& d = s.document();
    dot(s, 1, 1, 1701);
    dot(s, 1, 0, 32000);
    CHECK(s.undo().committed);
    const auto start = d.target();
    const auto bytes = d.history_bytes();
    const auto ink = raw(d, 1);
    Placement p{start, 2, 1, {1, 1, {7, 55, 255, 231}}};
    auto reject = [&](Placement q, Verdict verdict = Verdict::Invalid) {
        refused(accept(s, q), verdict);
        CHECK(d.target() == start && s.workspace().target() == start && d.history_bytes() == bytes);
        CHECK(d.undo_depth() == 1 && d.redo_depth() == 1 && raw(d, 1) == ink && !has_color(d));
        CHECK(d.layers().layer_count() == 2 && d.layers().last_layer_id() == 1);
    };
    for (int v : {INT_MIN, -1, 3, INT_MAX}) {
        auto q = p;
        q.x = v;
        reject(q);
        q = p;
        q.y = v;
        reject(q);
    }
    for (int v : {INT_MIN, -1, 0, 2, 32769, INT_MAX}) {
        auto q = p;
        q.image.width = v;
        reject(q);
        q = p;
        q.image.height = v;
        reject(q);
    }
    for (int n : {0, 1, 3, 4, 5, 8}) {
        auto q = p;
        q.image.rgba.resize(n);
        if (n == 4) q.image.rgba[3] = 0;
        reject(q);
    }
    for (Target t : {Target{}, Target{0, 0, 1}, Target{12, 0, 0}})
        reject({t, 0, 0, p.image});
    for (Target t : {Target{13, start.revision, 1}, Target{12, start.revision, 2}, Target{12, 0, 1}})
        reject({t, 0, 0, p.image}, Verdict::Stale);

    set_paint(s, {green});
    CHECK(s.mapped_ink({Event::Begin, 6, {2, 1, 0, true}}, {}).verdict == Verdict::Ready);
    reject(p, Verdict::Busy);
    CHECK(!d.snapshot() && d.drawing() && !has_color(d));
    CHECK(s.mapped_ink({Event::Move, 6, {1, 1, 4096, true}}, {}).verdict == Verdict::Ready);
    const auto live = raw(d, 1);
    CHECK(has_color(d) && live != ink);
    refused(accept(s, p), Verdict::Busy);
    refused(s.undo(), Verdict::Busy);
    refused(s.redo(), Verdict::Busy);
    CHECK(s.create_layer(start) == Verdict::Busy && s.set_locked(start, true) == Verdict::Busy);
    CHECK(s.set_visible(start, false) == Verdict::Busy && s.set_opacity(start, 2) == Verdict::Busy);
    CHECK(raw(d, 1) == live && d.history_bytes() == bytes);
    CHECK(s.capture_lost()->verdict == Verdict::Ready);
    CHECK(!has_color(d) && d.target() == start && raw(d, 1) == ink && d.redo_depth() == 1);
    CHECK(s.set_locked(start, true) == Verdict::Ready);
    refused(accept(s, p), Verdict::Stale);
    auto blocked = [&] {
        const auto t = d.target();
        refused(accept(s, {t, 0, 0, p.image}));
        refused(s.mapped_ink({Event::Begin, 1, {1, 1, 65535, true}}, {}));
        CHECK(t == d.target() && !d.drawing() && !s.workspace().drawing() && raw(d, 1) == ink);
    };
    blocked();
    CHECK(s.set_locked(d.target(), false) == Verdict::Ready);
    CHECK(s.set_visible(d.target(), false) == Verdict::Ready);
    blocked();
    CHECK(s.set_visible(d.target(), true) == Verdict::Ready);
    CHECK(s.set_opacity(d.target(), 0) == Verdict::Ready);
    blocked();
    CHECK(s.set_opacity(d.target(), 65535) == Verdict::Ready);
    CHECK(s.set_opacity(d.target(), -1) == Verdict::Invalid);
    CHECK(s.set_opacity(d.target(), 65536) == Verdict::Invalid);
    CHECK(add(s, p.image, 2, 1) == 2);
}

void sparse_masks() {
    // All occupancy patterns of one small patch, both page-sized and
    // straddling four tiles. Use a nonzero hidden RGB at every clear point.
    for (bool placed : {false, true}) for (unsigned mask = 0; mask < 64; ++mask) {
        const int x = placed ? 62 : 0, y = placed ? 63 : 0;
        Session s(70 + 64 * placed + mask, x + 3, y + 2);
        const auto& doc = s.document();
        Placement p{doc.target(), x, y, {3, 2, {}}};
        std::array<Rgba16, 6> expected{};
        std::array<bool, 4> tiles{};
        Bounds damage;
        for (int i = 0; i < 6; ++i) {
            const int u = x + i % 3, v = y + i / 3;
            const auto a = std::uint8_t(mask & (1u << i) ? 1 + 47 * i : 0);
            p.image.rgba.insert(p.image.rgba.end(), {71, 190, 142, a});
            expected[i] = color::from_srgb8({71, 190, 142, a});
            if (a) {
                damage.include({u, v, u + 1, v + 1});
                tiles[(v / 64) * 2 + u / 64] = true;
            }
        }
        const auto result = accept(s, p);
        if (!mask) {
            refused(result);
            CHECK(!has_color(doc) && !doc.undo_depth() && doc.target() == p.target);
            continue;
        }
        CHECK(result.committed && same(result.damage, damage));
        const auto id = *doc.undo_layer();
        std::size_t count = 0;
        for (bool used : tiles) count += used;
        CHECK(doc.layer_pixels(id).color_tile_count() == count);
        for (int i = 0; i < 6; ++i) {
            CHECK(layer_pixel(doc, id, x + i % 3, y + i / 3) == expected[i]);
            CHECK(composite(doc, x + i % 3, y + i / 3) == over(expected[i], white));
        }
        CHECK(s.undo().committed && !has_color(doc));
    }
}

// Opaque white on paper is visually unchanged until the artist draws below
// it. It still has its own alpha and must survive selection, Undo and Redo.
void white_cover() {
    const std::array<LayerModel::InitialLayer, 1> layers{{{{19}, "lines"}}};
    core::RasterSnapshot original(2, 1, layers, 19, 29, 600, 8);
    Canvas::Tile tile{};
    tile[0] = 17329;
    original.insert_tile(19, 0, 0, tile);
    Session s(32, std::move(original));
    const auto& d = s.document();
    CHECK(composite(d, 1, 0) == white);
    const auto cover = add(s, {1, 1, {255, 255, 255, 255}}, 1);
    CHECK(cover == 30 && layer_pixel(d, cover, 1, 0) == white);
    CHECK(layer_pixel(d, cover, 0, 0) == Rgba16{} && composite(d, 1, 0) == white);
    dot(s, 1, 0, 32577);
    CHECK(!d.layer_pixels(19).is_color() && d.layers().canvas(19).alpha(1, 0) == 32577);
    CHECK(composite(d, 1, 0) == white);
    select(s, cover);
    CHECK(s.set_visible(d.target(), false) == Verdict::Ready);
    CHECK(composite(d, 1, 0) == Rgba16{32958, 32958, 32958, 65535});
    CHECK(rejects([&] { (void)d.snapshot(); }));
    CHECK(s.set_visible(d.target(), true) == Verdict::Ready);
    CHECK(s.undo().committed && d.target().layer == cover && d.layers().canvas(19).alpha(0, 0) == 17329);
    CHECK(s.undo().committed && !has_color(d) && d.target().layer == 19);
    auto copy = d.snapshot();
    CHECK(copy && copy->dpi() == 600 && copy->layers().name(19) == "lines");
    CHECK(copy->layers().canvas(19).alpha(1, 0) == 0 && copy->layers().last_layer_id() == cover);
    CHECK(s.redo().committed && s.redo().committed && composite(d, 1, 0) == white);
    CHECK(layer_pixel(d, 31, 1, 0) == white && d.layers().canvas(19).alpha(1, 0) == 32577);
    CHECK(copy->layers().canvas(19).alpha(1, 0) == 0);
}

void limits() {
    using core::Document;
    const std::array<std::uint8_t, 4> tip{4, 77, 201, 160};
    auto put = [&](Document& d) { return d.accept_rgba8(d.target(), 0, 0, 1, 1, tip); };
    Document measure(20, 1, 1);
    CHECK(put(measure).committed);
    const auto charge = measure.history_bytes();
    CHECK(charge >= sizeof(core::LayerPixels::Tile));
    for (auto limit : {core::HistoryLimits{0, charge}, {1, 0}, {2, charge - 1}}) {
        Document d(21, 1, 1, limit);
        const auto r = put(d);
        refused(r);
        CHECK(r.history_limit_exceeded && !d.history_bytes() && !d.undo_depth() && !has_color(d));
        CHECK(d.layers().last_layer_id() == 1 && !d.target().revision);
    }
    Document capped(22, 65, 1, {2, charge});
    CHECK(put(capped).committed && put(capped).committed && capped.undo_depth() == 1);
    CHECK(capped.undo(capped.target()).committed && has_color(capped));
    const auto t = capped.target();
    const std::array<std::uint8_t, 8> across{255, 0, 0, 1, 4, 77, 201, 1};
    CHECK(capped.accept_rgba8(t, 63, 0, 2, 1, across).history_limit_exceeded);
    CHECK(capped.history_bytes() == charge && capped.redo_depth() == 1 && capped.redo(t).committed);
    CHECK(capped.layers().last_layer_id() == 4);

    // A large logical page with just a single synthetic color pixel.
    Document sparse(23, 32768, 32768);
    refused(sparse.accept_rgba8(sparse.target(), 0, 0, 32768, 513, tip));
    CHECK(sparse.accept_rgba8(sparse.target(), 32767, 32767, 1, 1, tip).committed);
    CHECK(sparse.history_bytes() == charge && sparse.layer_pixels(2).color_tile_count() == 1);
    CHECK(layer_pixel(sparse, 2, 32767, 32767) == color::from_srgb8({4, 77, 201, 160}));

    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    const std::array<LayerModel::InitialLayer, 1> original{{{{23}}}};
    Session ids(24, core::RasterSnapshot(1, 1, original, 23, last - 1));
    CHECK(add(ids, {1, 1, {10, 140, 20, 255}}) == last);
    CHECK(ids.undo().committed);
    refused(ids.redo());
    refused(accept(ids, {ids.document().target(), 0, 0, {1, 1, {4, 33, 160, 4}}}));
    CHECK(ids.document().redo_depth() == 1 && !has_color(ids.document()));
    Document revision(25, core::RasterSnapshot(1, 1, original, 23, 23, 72, last - 1));
    CHECK(put(revision).committed && revision.target().revision == last);
    refused(put(revision));
    refused(revision.undo(revision.target()));
}

void mixed_history() {
    Session s(30, 6, 3);
    const auto& d = s.document();
    const auto& layers = d.layers();
    dot(s, 1, 1, 37288);
    const auto ink = raw(d, 1);
    auto a = add(s, {1, 1, {22, 44, 255, 100}}, 2, 1);
    select(s, a);
    set_paint(s, {red});
    dot(s, 2, 1, 43210);
    const auto first = raw(d, a);
    auto b = add(s, {1, 1, {0, 200, 5, 88}}, 3, 1);
    select(s, b);
    set_paint(s, {}); // default black must still edit an RGBA layer
    dot(s, 3, 1, 18012);
    const auto second = raw(d, b);
    CHECK(s.set_opacity(d.target(), 31111) == Verdict::Ready);
    CHECK(s.create_layer(d.target()) == Verdict::Ready);
    const auto extra = d.target().layer;
    const auto bytes = d.history_bytes();
    CHECK(d.undo_depth() == 5 && d.saved_tile_count() == 2);
    for (int cycle = 0; cycle < 3; ++cycle) {
        select(s, b);
        CHECK(s.undo().committed && d.undo_layer() == b);
        CHECK(s.undo().committed && d.target().layer == a && raw(d, a) == first);
        CHECK(s.undo().committed && d.undo_layer() == a);
        CHECK(s.undo().committed && d.target().layer == 1 && !has_color(d));
        CHECK(raw(d, 1) == ink && s.undo().committed && d.redo_depth() == 5);
        CHECK(d.history_bytes() == bytes && !d.saved_tile_count() && !d.undo_depth());
        select(s, extra);
        CHECK(s.redo().committed && raw(d, 1) == ink);
        CHECK(s.redo().committed && s.redo().committed);
        CHECK(layers.layer_at(2).id > a);
        a = layers.layer_at(2).id;
        CHECK(d.undo_layer() == a && raw(d, a) == first);
        CHECK(s.redo().committed && s.redo().committed);
        CHECK(layers.layer_at(3).id > b && layers.layer_at(3).opacity == 31111);
        b = layers.layer_at(3).id;
        CHECK(raw(d, b) == second && d.target().layer == extra && layers.layer_at(4).id == extra);
        CHECK(d.history_bytes() == bytes && d.saved_tile_count() == 2 && !d.redo_depth());
    }
    CHECK(s.undo().committed && d.redo_depth() == 1);
    add(s, {1, 1, {23, 90, 255, 1}});
    CHECK(!d.redo_depth());
    refused(s.redo());
}

// Local controller packets exercise the same workspace and the existing
// black-ink Proposal action. No jobs are started and no request leaves the test.
void proposal_history() {
    using desktop::Control;
    using desktop::Action;
    Session s(31, 12, 4);
    const auto& d = s.document();
    const auto proposal = [&](bool present) {
        const auto t = d.target();
        const auto id = s.prepare({t, integration::Kind::Edit, "local", "test", Bounds{0, 0, 8, 4}});
        CHECK(id);
        if (present) {
            CHECK(s.present(id));
            CHECK(s.activate(Control::Scope) == Action::Handled);
            CHECK(s.activate(Control::Send) == Action::Send);
        }
        CHECK(s.dispatch(id, integration::Consent::Granted));
        CHECK(s.receive(id, t, integration::Edit{{{2, 1, 1, 30000}}}));
        if (present) CHECK(s.key(desktop::Key::Compare) == Action::Compare);
        else CHECK(s.preview(id));
        return id;
    };
    CHECK(s.activate(Control::Assistant) == Action::Handled);
    const auto pending = proposal(true);
    CHECK(s.workspace().comparing() && same(s.take_preview_damage(), {1, 0, 4, 3}));
    refused(accept(s, {d.target(), 10, 3, {1, 1, {11, 15, 22, 0}}}));
    CHECK(s.workspace().comparing() && s.take_preview_damage().empty());
    const auto accepted = accept(s, {d.target(), 10, 3, {1, 1, {11, 15, 22, 109}}});
    CHECK(accepted.committed && same(accepted.damage, {1, 0, 11, 4}));
    CHECK(s.take_preview_damage().empty() && !s.workspace().comparing());
    CHECK(s.status() == Verdict::Stale && !s.accept(pending).committed && s.reject(pending));
    const auto lower = *d.undo_layer();
    select(s, lower);
    const auto id = proposal(false);
    CHECK(s.accept(id).committed);
    const auto old = *d.undo_layer();
    select(s, old);
    CHECK(!d.layer_pixels(old).is_color() && layer_pixel(d, old, 2, 1).a == 30000);
    set_paint(s, {green});
    dot(s, 2, 1, 20000);
    const auto painted = raw(d, old);
    CHECK(d.undo_depth() == 3 && d.layer_pixels(old).is_color());
    CHECK(s.undo().committed && !d.layer_pixels(old).is_color());
    CHECK(s.undo().committed && d.target().layer == lower);
    CHECK(s.undo().committed && d.target().layer == 1 && !has_color(d));
    CHECK(s.redo().committed && s.redo().committed && s.redo().committed);
    const auto fresh = *d.undo_layer();
    CHECK(fresh != old && raw(d, fresh) == painted);
    select(s, fresh);
    CHECK(s.undo().committed && d.layers().canvas(fresh).alpha(2, 1) == 30000);
    CHECK(s.undo().committed && d.target().layer == d.layers().layer_at(2).id);
    CHECK(d.target().layer != lower);
}

} // namespace
} // namespace slopigment::studio::chroma_test

int main() {
    using namespace slopigment::studio::chroma_test;
    try {
        placement();
        admission();
        sparse_masks();
        white_cover();
        limits();
        mixed_history();
        proposal_history();
        composition_checks();
        pen_checks();
        allocation_checks();
        std::cout << "chroma checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
