// SPDX-License-Identifier: Apache-2.0
#include "product/theme/theme.hpp"
#include "modules/color/module.hpp"
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <set>
#include <span>
#include <string>

using namespace slopigment::studio;
namespace {
using desktop::Control;
using surface::List;
using surface::Op;
using surface::Rect;
using theme::CyberSprite;
using theme::Contrast;

double luminance(std::uint32_t rgb) {
    using Byte = std::uint8_t;
    const auto c = color::from_srgb8({Byte(rgb >> 16), Byte(rgb >> 8), Byte(rgb), 255});
    return (0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b) / 65535.;
}

void contrast() {
    for (auto mode : {Contrast::Standard, Contrast::High}) {
        const auto c = CyberSprite{mode}.colors();
        CHECK(c.face == 0xffffff && c.panel == desktop::Palette::panel);
        for (auto bg : {c.panel, c.face, c.disabled, c.selected}) {
            const auto ratio = [&](auto fg) { return (luminance(bg) + .05) / (luminance(fg) + .05); };
            CHECK(ratio(c.ink) >= (mode == Contrast::High ? 12 : 7));
            CHECK(ratio(c.muted) >= (mode == Contrast::High ? 7 : 4.5));
            CHECK(ratio(c.edge) >= 3);
        }
    }
}

bool inside(Rect r, Rect b) {
    return b.visible() && r.contains(b.x, b.y) &&
           std::int64_t(b.x) + b.width <= std::int64_t(r.x) + r.width &&
           std::int64_t(b.y) + b.height <= std::int64_t(r.y) + r.height;
}

// Recover the 8x8 mask from runs. A state mark crossing even a blank cell fails.
void check_glyph(std::span<const surface::Draw> tile, Rect box, desktop::Glyph expected) {
    desktop::Glyph bits{};
    const int dot = box.width / 8;
    Rect text{};
    for (const auto& d : tile.subspan(1)) {
        const auto r = d.bounds;
        CHECK(inside(tile.front().bounds, r));
        if (d.op == Op::Outline) {
            CHECK(inside({r.x+1,r.y+1,r.width-2,r.height-2}, box));
            continue;
        }
        if (text.visible())
            CHECK(r.x >= text.x + text.width || r.y >= text.y + text.height ||
                  r.x + r.width <= text.x || r.y + r.height <= text.y);
        if (d.op == Op::Text) text = r;
        if (r.x >= box.x + box.width || r.y >= box.y + box.height ||
            r.x + r.width <= box.x || r.y + r.height <= box.y) continue;
        CHECK(d.op == Op::Fill && inside(box, r) && r.height == dot && r.width % dot == 0);
        CHECK((r.x - box.x) % dot == 0 && (r.y - box.y) % dot == 0);
        auto& row = bits[std::size_t((r.y - box.y) / dot)];
        for (int x = r.x; x < r.x + r.width; x += dot) {
            const auto bit = std::uint8_t(128 >> ((x - box.x) / dot));
            CHECK(!(row & bit));
            row |= bit;
        }
    }
    CHECK(bits == expected);
}

void check_workspace(const desktop::Workspace& ws, const CyberSprite& style) {
    const auto& l = ws.layout();
    List out;
    style.workspace(out, ws);
    if (!l.tools.visible()) CHECK(out.empty());
    for (const auto& d : out) {
        CHECK(inside(l.tools, d.bounds) || inside(l.inspector, d.bounds) || inside(l.assistant, d.bounds));
        CHECK(d.rgb <= 0xffffff && (d.op == Op::Text) == !d.text.empty());
        if (d.op == Op::Text) CHECK(d.bounds.height == l.text_px);
    }
    // A button starts with a fill at the exact rectangle used for hit testing.
    auto next = std::find_if(out.begin(), out.end(), [&](const auto& d) {
        return d.bounds == l.bounds(Control::Brush);
    });
    for (std::size_t i = 1; i < desktop::control_count; ++i) {
        const auto key = static_cast<Control>(i);
        const auto item = ws.item(key);
        if (!item) continue;
        const auto r = l.bounds(key);
        CHECK(l.hit_test(r.x, r.y) == key);
        const auto first = next;
        CHECK(first != out.end() && first->op == Op::Fill && first->bounds == r);
        const auto c = style.colors();
        CHECK(first->rgb == (!item->enabled() ? c.disabled : item->expanded || item->checked ? c.selected : c.face));
        next = std::find_if_not(first, out.end(), [&](const auto& d) { return inside(r, d.bounds); });
        auto label = std::find_if(first, next, [](const auto& d) { return d.op == Op::Text; });
        const int size = 8 * l.dot_px;
        const int x = label == next ? r.x + (r.width - size) / 2 : label->bounds.x - 3*l.focus_px - size;
        check_glyph({first, next}, {x, r.y + (r.height - size) / 2, size, size}, item->glyph);
    }
    CHECK(next == out.end());
}

void layouts() {
    for (int dpi = 48; dpi <= 768; ++dpi) {
        const auto px = [dpi](int n) { return (n*dpi + 95)/96; };
        const int w = 2 * (2 * (px(48) + 2 * px(4)) + px(128));
        const int h = 6 * px(48) + 7 * px(4);
        for (bool left : {false, true}) {
            desktop::Workspace ws({w, h, dpi}, left);
            CHECK(ws.set_target({4, 2, UINT64_MAX}, true));
            CHECK(ws.activate(Control::Assistant) == desktop::Action::Handled);
            CHECK(ws.restore({1, ws.target(), desktop::Purpose::Consult, u8"試験", u8"試験"}, 32, 16, 42));
            ws.result_arrived();
            const CyberSprite style{left ? Contrast::High : Contrast::Standard};
            check_workspace(ws, style);
            ws.resize({px(1280), px(800), dpi});
            check_workspace(ws, style);
        }
    }
    for (auto v : {desktop::Viewport{1,1,768}, {223,316}, {224,316}, {479,800}, {INT_MAX,INT_MAX}})
        check_workspace(desktop::Workspace(v), {});
}

void actions() {
    const desktop::Workspace ws;
    const auto& l = ws.layout();
    namespace g = theme::glyph;
    const std::array icons{g::page, g::open, g::save, g::export_file, g::grid, g::frames, g::close};
    CHECK(std::set<desktop::Glyph>(icons.begin(), icons.end()).size() == icons.size());
    const surface::Action a{1,{4,4,48,48}};
    for (const auto& icon : icons) {
        CHECK(icon != desktop::Glyph{});
        std::set<std::vector<std::array<int,5>>> shapes;
        for (int flags = 0; flags < 8; ++flags) {
            auto action = a;
            action.enabled = (flags & 4) == 0;
            List out;
            CHECK(CyberSprite{}.button(out, l, action, (flags & 1) ? a.id : 0, u8"保存", icon, (flags & 2) != 0));
            check_glyph(out, {16,16,24,24}, icon);
            std::vector<std::array<int,5>> shape;
            for (const auto& d : out) {
                const auto b = d.bounds;
                CHECK(d.op != Op::Text);
                shape.push_back({int(d.op), b.x, b.y, b.width, b.height});
            }
            CHECK(shapes.insert(shape).second); // Distinct even with all colours removed.
        }
    }

    using E = surface::Event;
    surface::Overlay modal;
    const surface::Action b{2, {52,4,100,48}, false}, c{3, {152,4,120,48}};
    CHECK(modal.open({a,b,c}, 91));
    CHECK(modal.route({E::Next}).consumed && modal.focus() == c.id);
    List out;
    CyberSprite style;
    CHECK(style.button(out, l, b, modal.focus(), u8"保存", g::save));
    CHECK(out.front().rgb == style.colors().disabled && out[1].rgb == style.colors().edge);
    const auto split = out.size();
    CHECK(style.button(out, l, c, modal.focus(), u8"閉じる", g::close));
    CHECK(out[split + 1].rgb == style.colors().ink);
    CHECK(std::ranges::count(out, u8"閉じる", &surface::Draw::text) == 1);
    CHECK(modal.route({E::Down,52,4,8}).consumed && !modal.route({E::Up,52,4,8}).invoke);
    CHECK(modal.route({E::Activate}).invoke == c.id);
    CHECK(modal.route({E::Escape}).dismissed && modal.focus() == 91);
}

void labels() {
    desktop::Workspace ws({1920,1200,144});
    const auto& l = ws.layout();
    CyberSprite style;
    List out;
    std::u8string name = u8"絵と色 🎨";
    int width = 97;
    style.measure = [&](std::u8string_view value, int em) {
        CHECK(value == name && em == 24);
        return width;
    };
    CHECK(style.label(out, l, {12,8,97,48}, name));
    CHECK(out.front().bounds == Rect{12,20,97,24});
    CHECK(!style.label(out, l, {12,8,96,48}, name));
    width = -1;
    CHECK(!style.button(out, l, {1, {4,4,260,72}}, 1, name));
    name.clear();
    CHECK(out.size() == 1 && out.front().text == u8"絵と色 🎨");
    style.measure = {};
    CHECK(!style.label(out, l, {0,0,320,72}, u8"保存\n中止"));
    for (auto r : {Rect{}, {0,0,1,1}, {INT_MAX-1,0,48,48}, {0,INT_MAX,48,48}, {1,1,-1,48}})
        CHECK(!style.button(out, l, {1,r}, 1, u8"保存", theme::glyph::save));
    CHECK(!style.button(out, l, {0,{0,0,240,72}}, 0, u8"保存"));
    CHECK(out.size() == 1);
    CHECK(style.button(out, l, {1,{0,0,240,72}}, 0, out.front().text));
    CHECK(out.back().text == out.front().text);
    CHECK(ws.set_target({1,0,37}, true));
    style.workspace(out, ws);
    for (auto expected : {u8"ブラシ", u8"消しゴム", u8"元に戻す", u8"層 37", u8"ロック中"})
        CHECK(std::ranges::any_of(out, [&](const auto& d) { return d.text == expected; }));
    CHECK(std::ranges::none_of(out, [](const auto& d) { return d.text == u8"依頼の入力欄"; }));

    ws.resize({1280,800,96});
    CHECK(ws.set_target({1,0,UINT64_MAX}));
    for (int excess : {0, 1}) {
        // A 130 px caption column fits exactly ten digits. Never keep just one row.
        style.measure = [excess](auto line, int) { return 13 * int(line.size()) + excess; };
        out.clear();
        style.workspace(out, ws);
        std::u8string id;
        for (const auto& d : out)
            if (d.op == Op::Text && inside(l.bounds(Control::Layers), d.bounds)) id += d.text;
        CHECK(id == (excess ? u8"" : u8"18446744073709551615"));
    }
    style.measure = {};
    for (int h = 16; h <= 48; ++h) {
        out.clear();
        CHECK(style.button(out, l, {1,{0,0,160,h}}, 1, u8"保存", theme::glyph::save, true));
        for (const auto& d : out)
            if (d.op == Op::Text) CHECK(d.bounds.y + d.bounds.height <= out.back().bounds.y);
    }
}

void indicators() {
    desktop::Workspace ws;
    CyberSprite style;
    List out;
    CHECK(ws.key(desktop::Key::Next) == desktop::Action::Handled && ws.focus() == Control::Brush);
    for (bool focus : {true, false}) {
        out.clear();
        style.workspace(out, ws, focus);
        auto button = std::ranges::find(out, ws.layout().bounds(Control::Brush), &surface::Draw::bounds);
        CHECK(button != out.end() && (button+1)->rgb == (focus ? style.colors().ink : style.colors().edge));
    }
    int previous = 0;
    for (int p : {-1,0,1,50,99,100}) {
        desktop::Workspace narrow({480,316});
        CHECK(narrow.set_target({1,0,1}));
        CHECK(narrow.activate(Control::Assistant) == desktop::Action::Handled);
        CHECK(narrow.restore({1,narrow.target(),desktop::Purpose::Consult,u8"試験",u8"試験"},
                             16, 16, p < 0 ? std::nullopt : std::optional(p)));
        out.clear();
        style.workspace(out, narrow);
        int area = 0;
        for (const auto& d : out)
            if (d.op == Op::Fill && inside(narrow.layout().bounds(Control::Progress), d.bounds))
                area += d.bounds.width * d.bounds.height;
        CHECK(area > previous);
        previous = area;
    }
}

void drawing() {
    integration::Session s(1, 32, 16);
    const auto& ws = s.workspace();
    const auto layout = ws.layout();
    const auto target = ws.target();
    const int x = layout.canvas().x;
    const auto id = s.prepare({target, integration::Kind::Advice, "local", "fixture", {}});
    CHECK(id && s.dispatch(id, integration::Consent::Granted));
    using A = input::Action;
    using S = input::Source;
    CHECK(!s.pointer({S::Pen,1,A::Update,x+3,4,true,false,1024}));
    CHECK(s.pointer({S::Pen,1,A::Down,x+3,4,true,true,0}));
    const auto& layers = s.document().layers();
    CHECK(layers.sample_gray(3,4) == 65535);
    CHECK(s.pointer({S::Pen,1,A::Update,x+3,4,true,true,1024}));
    CHECK(s.receive(id, target, integration::Advice{"fixture"}));
    s.resize({1800,1000,144});
    check_workspace(ws, {});
    CHECK(ws.unread() && ws.owner() == 1 && ws.target() == target && ws.focus() == Control::Canvas);
    CHECK(ws.layout() == layout && !ws.item(Control::Undo)->enabled());
    CHECK(!s.pointer({S::Pen,2,A::Down,x+9,9,true,true,1024}));
    CHECK(s.pointer({S::Pen,1,A::Update,x+21,4,true,true,1024}));
    const auto up = s.pointer({S::Pen,1,A::Up,x+21,4,true,false,0});
    CHECK(up && up->committed);
    CHECK(!ws.drawing() && ws.layout().viewport.dpi == 144 && ws.item(Control::Undo)->enabled());
    check_workspace(ws, {Contrast::High});
    CHECK(layers.sample_gray(12,4) < 65535 && s.document().undo_depth() == 1);
    CHECK(s.undo().committed && layers.sample_gray(12,4) == 65535);
}
} // namespace

int main() {
    contrast();
    actions();
    labels();
    indicators();
    layouts();
    drawing();
}
