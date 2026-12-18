// SPDX-License-Identifier: Apache-2.0
#include "product/generation/chroma/test.hpp"
#include <array>
#include <climits>
#include <optional>

namespace slopigment::studio::chroma_test {
namespace {

Bounds difference(const std::vector<Rgba16>& a, const std::vector<Rgba16>& b, int width) {
    CHECK(a.size() == b.size());
    Bounds result;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        const int x = static_cast<int>(i) % width, y = static_cast<int>(i) / width;
        result.include({x, y, x + 1, y + 1});
    }
    return result;
}

void coverage(bool on_ink) {
    Session s(50, 70, 9);
    const auto& d = s.document();
    dot(s, 62, 4, 25003);
    dot(s, 67, 5, 32007);
    if (!on_ink) select(s, add(s, {2, 1, {255, 0, 0, 131, 8, 88, 242, 154}}, 63, 4));
    const auto start = d.target();
    const auto id = start.layer;
    const auto prior = raw(d, id);
    const auto depth = d.undo_depth();
    const Brush tip{2, 1};
    const Paint paint{{5009, 33117, 1421, 41000}, 0, 50007};
    const std::array path{
        Sample{60, 2, 0, true}, Sample{61, 3, 14890, true}, Sample{61, 3, 14890, true},
        Sample{61, 3, 1190, true}, Sample{65, 5, 62017, true}, Sample{68, 4, 4001, true},
        Sample{67, 2, 0, true}, Sample{8, 3, 15674, true}, Sample{INT_MIN, INT_MAX, 1100, true},
        Sample{69, 0, 65535, true}};
    std::vector<Rgba16> final;
    for (bool cancel : {true, false}) {
        set_paint(s, paint);
        Canvas mask(70, 9);
        Stroke line(mask, tip);
        auto before = prior;
        for (std::size_t i = 0; i < path.size(); ++i) {
            const auto sample = path[i];
            const auto r = s.mapped_ink({i ? Event::Move : Event::Begin, 8, sample}, i ? Brush{7} : tip);
            CHECK(r.verdict == Verdict::Ready && !r.committed && d.target() == start && d.drawing());
            CHECK(d.pending_bytes() && d.pending_bytes() <= d.history_limits().max_bytes);
            CHECK(d.undo_depth() == depth && d.undo_layer() == id && !d.snapshot());
            if (i == 1) {
                set_paint(s, {blue});
                refused(s.mapped_ink({Event::Move, 7, {50, 8, 65535, true}}, {}));
                refused(s.mapped_ink({Event::Cancel, 7, {}}, {}));
                CHECK(d.drawing() && s.workspace().owner() == 8);
            }
            line.append(sample);
            const auto after = raw(d, id);
            CHECK(same(r.damage, difference(before, after, 70)));
            if (!i || i == 2 || i == 3 || !sample.pressure || sample.x < 0) CHECK(r.damage.empty());
            for (int y = 0; y < 9; ++y)
                for (int x = 0; x < 70; ++x) {
                    const auto pos = std::size_t(y) * 70 + x;
                    auto component = [&](std::uint16_t c) {
                        constexpr auto divisor = 65535ULL * 65535;
                        const auto sum = std::uint64_t(c) * paint.deposit * mask.alpha(x, y);
                        return std::uint16_t((sum + divisor / 2) / divisor);
                    };
                    const auto ink = paint.foreground;
                    const Rgba16 src{component(ink.r), component(ink.g), component(ink.b), component(ink.a)};
                    CHECK(after[pos] == over(src, prior[pos]));
                }
            before = after;
        }
        // Zero pressure and an off-canvas sample each break interpolation.
        CHECK(layer_pixel(d, id, 32, 4) == Rgba16{});
        const auto r = s.mapped_ink({cancel ? Event::Cancel : Event::End, 8, {}}, {});
        CHECK(!d.drawing() && !s.workspace().drawing() && !d.pending_bytes());
        CHECK(r.verdict == Verdict::Ready && r.committed != cancel);
        if (cancel) {
            CHECK(d.target() == start && d.undo_depth() == depth && raw(d, id) == prior);
            CHECK(has_color(d) != on_ink && same(r.damage, difference(prior, before, 70)));
            final = before;
        } else {
            CHECK(r.damage.empty() && raw(d, id) == final && d.undo_depth() == depth + 1);
            CHECK(d.target().revision == start.revision + 1 && has_color(d));
        }
    }
    const auto undo = s.undo();
    CHECK(undo.committed && raw(d, id) == prior && has_color(d) != on_ink);
    CHECK(same(undo.damage, difference(prior, final, 70)));
    CHECK(s.redo().committed && raw(d, id) == final);
    dot(s, 20, 4);
    CHECK(layer_pixel(d, id, 20, 4) == blue);
}

void expressive_coverage() {
    // Replay a pressure-sensitive stroke across tile boundaries through
    // both storage paths. Only Begin supplies the brush; redo must retain it.
    for (auto tip : {Brush{12, 0, false, TipShape::Flat},
                     Brush{12, 0, false, TipShape::Soft},
                     Brush{12, 0, false, TipShape::Round, 90},
                     Brush{12, 0, false, TipShape::Ink}}) {
        Session gray(60, 135, 70), color(61, 135, 70);
        set_paint(color, {red});
        Canvas mask(135, 70);
        const WidthDynamics width{true, true, 85};
        Stroke stroke(mask, tip, width);
        for (auto* s : {&gray, &color}) {
            const auto& d = s->document();
            const auto prior = raw(d, 1);
            for (bool cancel : {true, false}) {
                const Sample start{0, 6, 65535, true}, end{130, 68, 34000, true};
                if (s == &gray && cancel) {
                    stroke.append(start);
                    stroke.append(end);
                }
                CHECK(s->mapped_ink({Event::Begin, 5, start}, tip, width).verdict == Verdict::Ready);
                CHECK(s->mapped_ink({Event::Move, 5, end}, {}).verdict == Verdict::Ready);
                for (int y = 0; y < 70; ++y) {
                    for (int x = 0; x < 135; ++x) {
                        const auto a = mask.alpha(x, y);
                        CHECK(layer_pixel(d, 1, x, y) == Rgba16{s == &gray ? std::uint16_t{0} : a, 0, 0, a});
                    }
                }
                const auto r = s->mapped_ink({cancel ? Event::Cancel : Event::End, 5, {}}, {});
                CHECK(r.verdict == Verdict::Ready && r.committed != cancel);
                if (cancel) CHECK(raw(d, 1) == prior && d.undo_depth() == 0);
            }
            const auto final = raw(d, 1);
            CHECK(has_color(d) == (s == &color) && d.undo_depth() == 1);
            CHECK(s->undo().committed && raw(d, 1) == prior);
            CHECK(s->redo().committed && raw(d, 1) == final);
            dot(*s, 0, 6, 65535, {12, 0, true, TipShape::Flat, 100});
            CHECK(layer_pixel(d, 1, 0, 14) == Rgba16{});
            CHECK(s->undo().committed && raw(d, 1) == final);
        }
    }
}

void buildup_on_document() {
    constexpr Brush tip{5, 1, false, TipShape::Round, 0, Deposition::Buildup};
    constexpr auto flow = 36001;
    Session gray(67, 132, 134), color(68, 132, 134), uniform(69, 132, 134);
    set_paint(gray, {black, 0, flow});
    set_paint(color, {red, 0, flow});
    set_paint(uniform, {red, 0, flow});
    const auto paint = [&](Session& s, Brush brush, bool cancel) {
        const auto& d = s.document();
        const auto before = d.target();
        const auto prior = raw(d, before.layer);
        const auto post = [&](Event kind, Sample sample = {}) {
            const auto result = s.mapped_ink({kind, 9, sample}, brush);
            CHECK(result.verdict == Verdict::Ready);
            return result;
        };
        CHECK(!post(Event::Begin, {12, 65, 65535, true}).damage.empty());
        post(Event::Move, {114, 65, 65535, true});
        const auto once = layer_pixel(d, before.layer, 64, 65).a;
        post(Event::Move, {114, 20, 65535, true});
        post(Event::Move, {64, 20, 65535, true});
        post(Event::Move, {64, 114, 65535, true});
        const auto crossing = layer_pixel(d, before.layer, 64, 65).a;
        CHECK(brush.builds_up() ? crossing > once && crossing < 65535 : crossing == once);
        CHECK(layer_pixel(d, before.layer, 5, 4) == Rgba16{});
        const auto preview = raw(d, before.layer);
        const auto end = post(cancel ? Event::Cancel : Event::End);
        CHECK(end.committed != cancel);
        if (cancel) CHECK(d.target() == before && raw(d, before.layer) == prior && !d.undo_depth());
        return preview;
    };
    const auto g = paint(gray, tip, true);
    CHECK(paint(gray, tip, false) == g);
    CHECK(!has_color(gray.document())); // lower flow does not promote black ink
    const auto c = paint(color, tip, true);
    CHECK(paint(color, tip, false) == c);
    CHECK(has_color(color.document()) && g.size() == c.size());
    for (std::size_t i = 0; i < c.size(); ++i)
        CHECK(c[i] == Rgba16{g[i].a, 0, 0, g[i].a});
    paint(uniform, {5, 1}, false);
    for (auto* s : {&gray, &color}) {
        CHECK(s->undo().committed && layer_pixel(s->document(), 1, 64, 65) == Rgba16{});
        // A subsequent pen selection does not affect deterministic redo.
        set_paint(*s, {blue, 0, 1});
        CHECK(s->redo().committed && raw(s->document(), 1) == (s == &gray ? g : c));
        const auto& d = s->document();
        const auto at = d.target();
        const auto depth = d.undo_depth();
        const auto saved = raw(d, 1);
        set_paint(*s, {black, 0, 0});
        CHECK(s->mapped_ink({Event::Begin, 9, {42, 31, 65535, true}}, tip).damage.empty());
        CHECK(!s->mapped_ink({Event::End, 9, {}}, {}).committed);
        CHECK(d.target() == at && raw(d, 1) == saved && d.undo_depth() == depth);
        set_paint(*s, {black, 0, flow, true});
        refused(s->mapped_ink({Event::Begin, 9, {42, 31, 65535, true}}, tip));
        CHECK(d.target() == at && !d.drawing() && raw(d, 1) == saved);
        // Invalid wet combination didn't reserve or lock the pointer.
        set_paint(*s, {black});
        dot(*s, 42, 31, 65535, tip);
    }

    for (const auto ink : {black, red}) {
        Session huge(70, 32768, 32768);
        const auto& d = huge.document();
        const auto at = d.target();
        set_paint(huge, {ink});
        const Brush wide{40, 1, false, TipShape::Soft, 0, Deposition::Buildup};
        CHECK(!huge.mapped_ink({Event::Begin, 1, {0, 0, 65535, true}}, wide).damage.empty());
        const auto abort = huge.mapped_ink({Event::Move, 1, {32767, 32767, 65535, true}}, {});
        CHECK(abort.verdict == Verdict::Invalid && !abort.history_limit_exceeded);
        CHECK(!abort.damage.empty() && d.target() == at && !has_color(d) &&
              !d.pending_bytes() && !d.drawing() && !huge.workspace().drawing());
        CHECK(layer_pixel(d, 1, 0, 0) == Rgba16{});
    }
}

void capture_and_settings() {
    Session s(51, 7, 5), other(52, 7, 5);
    const auto& d = s.document();
    const auto start = d.target();
    set_paint(s, {red});
    for (const auto invalid : {Paint{{3, 1, 0, 2}}, Paint{{0, 99, 0, 0}}, Paint{{0, 1, 3, 2}},
                               Paint{green, -1}, Paint{green, 65536}, Paint{green, 0, -1},
                               Paint{green, 0, 65536}}) {
        CHECK(rejects([&] { set_paint(s, invalid); }));
    }
    CHECK(d.target() == start && !d.undo_depth() && !has_color(d));
    refused(s.mapped_ink({Event::Begin, 0, {2, 2, 65535, false}}, {}));
    refused(s.mapped_ink({Event::Move, 0, {2, 2, 65535, true}}, {}));
    for (Brush b : {Brush{0}, {1, 2}, {1025}, {2, -1}, {1, 0, false, TipShape::Soft, 101},
                    {1, 0, false, static_cast<TipShape>(255)}})
        refused(s.mapped_ink({Event::Begin, 0, {2, 2, 65535, true}}, b));
    CHECK(!d.drawing() && !s.workspace().drawing() && !has_color(d));
    CHECK(s.mapped_ink({Event::Begin, 0, {2, 2, 0, true}}, {}).damage.empty());
    CHECK(!s.mapped_ink({Event::End, 0, {}}, {}).committed && d.target() == start);
    dot(other, 2, 2);
    CHECK(!has_color(other.document()) && layer_pixel(other.document(), 1, 2, 2) == black);
    dot(s, 2, 2);
    CHECK(layer_pixel(d, 1, 2, 2) == red);
    CHECK(s.undo().committed && !has_color(d));
    const auto before = d.target();
    for (const Paint p : {Paint{{}}, Paint{green, 0, 0}, Paint{green, 65535, 0, true}}) {
        set_paint(s, p);
        CHECK(s.mapped_ink({Event::Begin, 0, {1, 1, 65535, true}}, {}).damage.empty());
        CHECK(!s.mapped_ink({Event::End, 0, {6, 3, 65535, true}}, {}).committed);
        CHECK(d.target() == before && !has_color(d) && d.redo_depth() == 1);
    }
    CHECK(s.redo().committed && layer_pixel(d, 1, 2, 2) == red);
    set_paint(s, {green});
    const auto old = raw(d, 1);
    const auto canvas = s.workspace().layout().canvas();
    input::PointerInput pen{input::Source::Pen, 17, input::Action::Update,
                            canvas.x + 2, canvas.y + 2, true, false, 1024};
    CHECK(!s.pointer(pen));
    pen.action = input::Action::Down;
    CHECK(!s.pointer(pen) && raw(d, 1) == old);
    pen.contact = true;
    pen.pressure = 0;
    CHECK(s.pointer(pen)->damage.empty() && d.drawing());
    refused(s.mapped_ink({Event::End, 17, {}}, {}), Verdict::Busy);
    pen.action = input::Action::Update;
    pen.pressure = 1024;
    CHECK(!s.pointer(pen)->damage.empty() && layer_pixel(d, 1, 2, 2) == green);
    CHECK(!s.capture_lost()->damage.empty() && raw(d, 1) == old);
    CHECK(!d.drawing() && !s.workspace().drawing() && !s.capture_lost());
}

void pickup_and_erase() {
    Session s(53, 9, 1);
    const auto& d = s.document();
    const auto id = add(s, {1, 1, {0, 0, 255, 255}}, 1);
    select(s, id);
    set_paint(s, {red, 65535, 30001, true});
    CHECK(s.mapped_ink({Event::Begin, 1, {1, 0, 65535, true}}, {}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 1, {7, 0, 65535, true}}, {}).committed);
    CHECK(layer_pixel(d, id, 7, 0) == Rgba16{0, 0, 30001, 30001});
    CHECK(s.undo().committed);
    set_paint(s, {red, 65535, 30001, false});
    dot(s, 1, 0);
    CHECK(layer_pixel(d, id, 1, 0) == Rgba16{30001, 0, 35534, 65535});
    const auto prior = raw(d, id);
    dot(s, 1, 0, 20003, {1, 1, true});
    CHECK(layer_pixel(d, id, 1, 0) == scale(prior[1], 65535 - 20003));
    CHECK(s.undo().committed && raw(d, id) == prior);
    dot(s, 1, 0, 65535, {3, 1, true});
    CHECK(d.layer_pixels(id).color_tile_count() == 0 && layer_pixel(d, id, 1, 0) == Rgba16{});
    CHECK(composite(d, 1, 0) == white);
    CHECK(s.undo().committed && raw(d, id) == prior);
    CHECK(s.redo().committed && !d.layer_pixels(id).color_tile_count());
    const auto after = d.target();
    CHECK(s.mapped_ink({Event::Begin, 1, {5, 0, 65535, true}}, {1, 0, true}).damage.empty());
    CHECK(!s.mapped_ink({Event::End, 1, {}}, {}).committed && d.target() == after);

    Session ink(54, 1, 1);
    const auto& doc = ink.document();
    dot(ink, 0, 0, 23456);
    set_paint(ink, {green});
    dot(ink, 0, 0);
    CHECK(layer_pixel(doc, 1, 0, 0) == green);
    // Same opaque swatch on a saturated pixel is a true no-op.
    const auto saturated = doc.target();
    CHECK(ink.mapped_ink({Event::Begin, 1, {0, 0, 65535, true}}, {}).damage.empty());
    CHECK(!ink.mapped_ink({Event::End, 1, {}}, {}).committed && doc.target() == saturated);
    dot(ink, 0, 0, 65535, {1, 0, true});
    CHECK(composite(doc, 0, 0) == white && layer_pixel(doc, 1, 0, 0) == Rgba16{});
    doc.layer_pixels(1).visit_tiles([](int, int, const auto&) { CHECK(false); });
    CHECK(ink.undo().committed && ink.undo().committed);
    CHECK(!has_color(doc) && doc.layers().canvas(1).alpha(0, 0) == 23456);
    CHECK(ink.redo().committed && ink.redo().committed && composite(doc, 0, 0) == white);
}

void wet_pressure_peak() {
    const auto run = [](bool ramp) {
        Session s(56, 7, 1);
        const auto& d = s.document();
        const auto id = add(s, {1, 1, {0, 0, 255, 255}});
        select(s, id);
        set_paint(s, {red, 32768, 65535, true});
        const Sample peak{0, 0, 65535, true}, soft{0, 0, 12345, true};
        CHECK(s.mapped_ink({Event::Begin, 1, ramp ? soft : peak}, {}).verdict == Verdict::Ready);
        if (ramp) {
            CHECK(s.mapped_ink({Event::Move, 1, peak}, {}).verdict == Verdict::Ready);
            CHECK(s.mapped_ink({Event::Move, 1, soft}, {}).damage.empty());
            CHECK(s.mapped_ink({Event::Move, 1, peak}, {}).damage.empty());
        }
        CHECK(s.mapped_ink({Event::End, 1, {5, 0, 65535, true}}, {}).committed);
        CHECK(layer_pixel(d, id, 5, 0) == Rgba16{32767, 0, 32768, 65535});
        return raw(d, id);
    };
    CHECK(run(false) == run(true));
}

void long_move() {
    // Only the corner dab should execute. The second input would need more
    // than the per-packet area allowance even with a one-pixel spacing.
    Session s(58, 32768, 32768);
    const auto& d = s.document();
    const auto id = add(s, {1, 1, {255, 0, 0, 255}});
    select(s, id);
    const auto t = d.target();
    const auto bytes = d.history_bytes();
    set_paint(s, {blue});
    const auto start = s.mapped_ink({Event::Begin, 9, {0, 0, 65535, true}}, {21, 1});
    CHECK(same(start.damage, {0, 0, 22, 22}) && layer_pixel(d, id, 0, 0) == blue);
    const auto failed = s.mapped_ink({Event::Move, 9, {32767, 32767, 65535, true}}, {});
    CHECK(failed.verdict == Verdict::Invalid && !failed.committed && !failed.history_limit_exceeded);
    CHECK(same(failed.damage, start.damage) && d.target() == t && s.workspace().target() == t);
    CHECK(!s.workspace().drawing() && !d.drawing() && d.history_bytes() == bytes);
    CHECK(d.undo_depth() == 1 && !d.pending_bytes() && d.layer_pixels(id).color_tile_count() == 1);
    CHECK(layer_pixel(d, id, 0, 0) == red && layer_pixel(d, id, 1, 0) == Rgba16{});
    CHECK(composite(d, 32767, 32767) == white);
    dot(s, 32767, 32767);
    CHECK(layer_pixel(d, id, 32767, 32767) == blue && d.layer_pixels(id).color_tile_count() == 2);
    CHECK(s.undo().committed && d.layer_pixels(id).color_tile_count() == 1);
}

void contact_budget() {
    core::Document d(55, 132, 4, {3, 65536});
    const core::BrushPaint paint{red};
    const auto t = d.target();
    const auto down = d.ink(t, {Event::Begin, 3, {1, 1, 5678, true}}, {}, paint);
    CHECK(!down.damage.empty() && has_color(d) && d.pending_bytes() <= 65536);
    const auto failed = d.ink(t, {Event::End, 3, {131, 3, 65535, true}});
    CHECK(failed.verdict == Verdict::Invalid && failed.history_limit_exceeded && !failed.committed);
    CHECK(same(failed.damage, down.damage) && !has_color(d) && !d.drawing() && d.target() == t);
    CHECK(!d.history_bytes() && !d.pending_bytes() && !d.undo_depth() && !d.redo_depth());
    for (int i = 0; i < 5; ++i) {
        CHECK(d.ink(d.target(), {Event::Begin, 3, {1, 1, 6001, true}}, {}, paint).verdict == Verdict::Ready);
        CHECK(d.ink(d.target(), {Event::End, 3, {}}).committed);
        CHECK(d.history_bytes() <= 65536 && d.undo_depth() == 1);
    }
    const auto color = raw(d, 1);
    CHECK(d.undo(d.target()).committed && has_color(d) && raw(d, 1) != color);
    CHECK(d.redo(d.target()).committed && raw(d, 1) == color);
    CHECK(d.undo(d.target()).committed);
    const auto prior = raw(d, 1);
    const auto bytes = d.history_bytes();
    const auto before = d.target();
    CHECK(d.ink(before, {Event::Begin, 8, {5, 1, 65535, true}}, {}, paint).verdict == Verdict::Ready);
    CHECK(d.ink(before, {Event::Move, 8, {130, 1, 65535, true}}).history_limit_exceeded);
    CHECK(raw(d, 1) == prior && d.history_bytes() == bytes && d.target() == before);
    CHECK(d.redo(before).committed && raw(d, 1) == color);

    // The two mask tiles fit together with only one of the two replacements.
    // A rejection midway through a single packet must not leave that tile.
    core::Document partial(57, 65, 3, {4, 85000});
    const auto target = partial.target();
    const auto first = partial.ink(target, {Event::Begin, 1, {63, 1, 65535, true}}, {}, paint);
    refused(first);
    CHECK(first.history_limit_exceeded && !partial.drawing() && !has_color(partial));
    CHECK(partial.target() == target && !partial.undo_depth() && !partial.history_bytes());
    CHECK(composite(partial, 63, 1) == white && composite(partial, 64, 1) == white);
}

} // namespace
void pen_checks() {
    coverage(false);
    coverage(true);
    expressive_coverage();
    buildup_on_document();
    capture_and_settings();
    pickup_and_erase();
    wet_pressure_peak();
    long_move();
    contact_budget();
}
} // namespace slopigment::studio::chroma_test
