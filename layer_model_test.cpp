// SPDX-License-Identifier: Apache-2.0
#include "layer_model.hpp"
#include "stroke.hpp"
#include "test_support.hpp"
#include <iostream>
#include <utility>

using namespace slopigment;

namespace {
void paper_and_corners() {
    for (auto [w, h] : {std::pair{257, 129}, std::pair{1920, 1080}, std::pair{4096, 4096},
                        std::pair{32768, 32768}}) {
        LayerModel doc(w, h);
        CHECK(doc.width() == w && doc.height() == h && doc.layer_count() == 2);
        const auto paper = doc.layer_at(0);
        const auto ink = doc.layer_at(1);
        CHECK(paper.id == LayerModel::paper_id && paper.visible && paper.opacity == 65535);
        CHECK(ink.id != paper.id && ink.id == doc.selected_id());
        CHECK(ink.visible && ink.opacity == 65535);
        const Sample corners[]{{0, 0, 65535, true}, {w - 1, 0, 32768, true},
                               {0, h - 1, 12345, true}, {w - 1, h - 1, 1, true}};
        for (auto s : corners) {
            CHECK(doc.canvas(ink.id).alpha(s.x, s.y) == 0);
            CHECK(doc.sample_gray(s.x, s.y) == 65535);
        }
        CHECK(doc.selected_canvas().tile_count() == 0);
        Stroke pen(doc.selected_canvas(), {1});
        for (auto s : corners) {
            pen.append(s);
            pen.finish();
        }
        for (auto s : corners) {
            CHECK(doc.canvas(ink.id).alpha(s.x, s.y) == s.pressure);
            CHECK(doc.sample_gray(s.x, s.y) == 65535 - s.pressure);
        }
        CHECK(doc.sample_gray(w / 2, h / 2) == 65535);
        CHECK(doc.selected_canvas().tile_count() <= 16);
    }
}

void order_and_selection() {
    LayerModel doc(257, 129);
    const auto a = doc.selected_id();
    auto& original = doc.selected_canvas();
    original.dab({256, 128, 11111, true}, 1);
    const auto b = doc.create_layer();
    CHECK(doc.selected_id() == b && doc.selected_canvas().tile_count() == 0);
    doc.selected_canvas().dab({64, 63, 22222, true}, 1);
    doc.set_opacity(b, 40000);
    doc.set_visible(b, false);
    const auto c = doc.create_layer();
    CHECK(doc.selected_id() == c && a != b && b != c && a != c);
    doc.selected_canvas().dab({0, 0, 33333, true}, 1);
    CHECK(doc.layer_at(1).id == a && doc.layer_at(2).id == b && doc.layer_at(3).id == c);

    doc.select_layer(a);
    doc.move_layer(a, 3);
    CHECK(doc.layer_at(1).id == b && doc.layer_at(2).id == c && doc.layer_at(3).id == a);
    CHECK(!doc.layer_at(1).visible && doc.layer_at(1).opacity == 40000);
    CHECK(doc.selected_id() == a && &doc.selected_canvas() == &original);
    doc.move_layer(c, 1);
    doc.move_layer(c, 1); // same position
    CHECK(doc.layer_at(0).id == LayerModel::paper_id);
    CHECK(doc.layer_at(1).id == c && doc.layer_at(2).id == b && doc.layer_at(3).id == a);
    CHECK(doc.selected_id() == a && doc.canvas(a).alpha(256, 128) == 11111);
    CHECK(doc.canvas(b).alpha(64, 63) == 22222 && doc.canvas(c).alpha(0, 0) == 33333);
    CHECK(doc.sample_gray(64, 63) == 65535 && doc.sample_gray(256, 128) == 54424);

    doc.delete_layer(c);
    CHECK(doc.selected_id() == a && doc.sample_gray(0, 0) == 65535);
    doc.delete_layer(a);
    CHECK(doc.selected_id() == b && doc.layer_count() == 2);
    doc.selected_canvas().dab({64, 63, 65535, true}, 1);
    CHECK(doc.sample_gray(64, 63) == 65535 && doc.canvas(b).alpha(64, 63) == 65535);
    doc.set_visible(b, true);
    CHECK(doc.sample_gray(64, 63) == 25535);
    const auto d = doc.create_layer();
    CHECK(d != a && d != b && d != c && doc.selected_canvas().tile_count() == 0);
    doc.select_layer(b);
    doc.delete_layer(b);
    CHECK(doc.selected_id() == d && doc.layer_at(1).id == d);
    CHECK(rejects([&] { doc.delete_layer(d); }));
    CHECK(doc.layer_count() == 2 && doc.selected_id() == d);
}

void compositing() {
    LayerModel doc(1, 1);
    const auto lower = doc.selected_id();
    doc.selected_canvas().dab({0, 0, 32768, true}, 1);
    CHECK(doc.sample_gray(0, 0) == 32767);
    const auto upper = doc.create_layer();
    doc.selected_canvas().dab({0, 0, 32768, true}, 1);
    CHECK(doc.sample_gray(0, 0) == 16383);
    doc.set_opacity(upper, 32768); // effective upper alpha is 16384
    CHECK(doc.sample_gray(0, 0) == 24575);
    doc.set_visible(lower, false);
    CHECK(doc.sample_gray(0, 0) == 49151);
    doc.set_opacity(upper, 1);
    CHECK(doc.sample_gray(0, 0) == 65534); // 32768 / 65535 rounds up
    doc.set_visible(upper, false);
    CHECK(doc.sample_gray(0, 0) == 65535);
    doc.set_visible(upper, true);
    doc.set_opacity(upper, 0);
    CHECK(doc.sample_gray(0, 0) == 65535 && doc.canvas(upper).alpha(0, 0) == 32768);
    doc.set_opacity(upper, 65535);
    doc.set_visible(lower, true);
    CHECK(doc.sample_gray(0, 0) == 16383);
}

void invalid_operations() {
    for (auto [w, h] : {std::pair{0, 1}, std::pair{1, -1}, std::pair{32769, 1}, std::pair{1, 32769}})
        CHECK(rejects([&] { LayerModel invalid(w, h); }));

    LayerModel doc(257, 129);
    const auto ink = doc.selected_id();
    const auto removed = doc.create_layer();
    doc.delete_layer(removed);
    const auto top = doc.create_layer();
    doc.selected_canvas().dab({256, 128, 65535, true}, 1);
    for (auto id : {LayerModel::paper_id, removed, LayerId{999}}) {
        CHECK(rejects([&] { doc.select_layer(id); }));
        CHECK(rejects([&] { (void)doc.canvas(id); }));
        CHECK(rejects([&] { doc.set_visible(id, false); }));
        CHECK(rejects([&] { doc.set_opacity(id, 0); }));
        CHECK(rejects([&] { doc.move_layer(id, 1); }));
        CHECK(rejects([&] { doc.delete_layer(id); }));
    }
    CHECK(rejects([&] { doc.move_layer(top, 0); }));
    CHECK(rejects([&] { doc.move_layer(ink, doc.layer_count()); }));
    CHECK(rejects([&] { (void)doc.layer_at(doc.layer_count()); }));
    CHECK(rejects([&] { doc.set_opacity(top, -1); }));
    CHECK(rejects([&] { doc.set_opacity(top, 65536); }));
    for (auto [x, y] : {std::pair{-1, 0}, std::pair{0, -1}, std::pair{257, 128}, std::pair{256, 129}})
        CHECK(rejects([&] { (void)doc.sample_gray(x, y); }));
    CHECK(doc.layer_count() == 3 && doc.layer_at(0).id == LayerModel::paper_id);
    CHECK(doc.layer_at(0).visible && doc.layer_at(0).opacity == 65535);
    CHECK(doc.layer_at(1).id == ink && doc.layer_at(2).id == top);
    CHECK(doc.selected_id() == top && doc.sample_gray(256, 128) == 0);
}
} // namespace

int main() {
    try {
        paper_and_corners();
        order_and_selection();
        compositing();
        invalid_operations();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "PASS sparse paper and corners, layer order, selection, opacity, invalid operations\n";
}
