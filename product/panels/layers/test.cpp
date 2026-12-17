// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/tests.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include <climits>
#include <cmath>
#include <set>

namespace slopigment::studio::dockui::layers::tests {
namespace {
double luminance(std::uint32_t color) {
    const auto linear = [&](unsigned shift) {
        const double v = ((color>>shift)&255u)/255.;
        return v <= .04045 ? v/12.92 : std::pow((v+.055)/1.055,2.4);
    };
    return .2126*linear(16)+.7152*linear(8)+.0722*linear(0);
}

void geometry(const Rig& r) {
    const auto& view = r.view;
    CHECK(!view.paint.empty() && view.paint.front().bounds == r.area);
    CHECK(view.paint.front().rgb == workbench::Palette{}.panel);
    const auto paper = text_box(view,u8"白紙　固定");
    CHECK(paper.visible() && text_box(view,u8"合成プレビュー").visible());
    for (const auto* s : {u8"レイヤー",u8"新規",u8"原稿は変わりません",u8"通常",u8"乗算",
                          u8"スクリーン",u8"マスク",u8"色見本",u8"下の層でクリップ",
                          u8"100% 非表示 ロック",u8"層 10 の不透明度"}) {
        if (!text_box(view,s).visible())
            throw std::runtime_error("missing "+gui::bytes(s)+" at dpi "+std::to_string(r.dpi));
    }
    std::vector<Rect> text;
    std::vector<const surface::Draw*> fills;
    for (const auto& d : view.paint) {
        CHECK(inside(r.area,d.bounds) && d.rgb <= 0xffffff);
        if (d.op == surface::Op::Fill) {
            fills.push_back(&d);
            for (const auto& earlier : text) CHECK(!intersects(d.bounds,earlier));
        }
        if (d.op != surface::Op::Text) continue;
        CHECK(!d.text.empty() && assistant::valid_utf8(gui::bytes(d.text)));
        const auto bg = std::find_if(fills.rbegin(),fills.rend(),[&](const auto* fill) {
            return intersects(fill->bounds,d.bounds);
        });
        CHECK(bg != fills.rend() && inside((*bg)->bounds,d.bounds));
        const double fg = luminance(d.rgb)+.05, back = luminance((*bg)->rgb)+.05;
        CHECK(std::max(fg,back)/std::min(fg,back) >= 4.5);
        for (const auto& earlier : text) CHECK(!intersects(d.bounds,earlier));
        text.push_back(d.bounds);
    }
    std::set<Id> ids;
    std::set<Text> labels;
    std::size_t rows = 0, current = 0;
    int last = r.area.y;
    for (const auto& c : view.controls) {
        const auto& hit = c.hit;
        const auto b = hit.bounds;
        CHECK(hit.id && ids.insert(hit.id).second && inside(r.area,b));
        CHECK(labels.insert(c.label).second && !c.label.empty() && !c.operation.empty());
        CHECK(assistant::valid_utf8(gui::bytes(c.label)));
        CHECK(b.width >= 24*r.dpi/96 && b.height >= 24*r.dpi/96);
        CHECK(!intersects(b,paper));
        for (const auto& other : view.controls)
            if (hit.id != other.hit.id) CHECK(!intersects(b,other.hit.bounds));
        CHECK(std::ranges::any_of(view.paint,[&](const auto& d) { return inside(b,d.bounds); }));
        const auto cmd = r.panel.binding(hit.id);
        CHECK(cmd && cmd->operation == c.operation && cmd->expected == r.doc.target());
        if (c.operation == op::select) {
            const auto row = r.stack.layer_at(r.stack.layer_count()-1-rows);
            CHECK(cmd->layer && row.id == cmd->layer && last <= b.y && bottom(b) <= paper.y);
            CHECK(c.selected == (cmd->layer == r.doc.target().layer));
            CHECK(r.find(op::visible,cmd->layer).selected == row.visible);
            CHECK(r.find(op::lock,cmd->layer).selected == r.doc.locked(row.id));
            ++rows;
            current += c.selected;
            last = bottom(b);
        }
    }
    CHECK(rows >= 3 && current == 1);
    CHECK(r.find(op::mode,0,0).selected && r.find(op::mask,0,0).selected);
    CHECK(!r.find(op::clip).selected && r.find(op::clip).hit.enabled);
}

void layouts() {
    Rig r;
    r.draw();
    const auto lower = r.find(op::select,1).hit.id;
    r.click(r.find(op::create));
    CHECK(r.find(op::select,1).hit.id == lower);
    for (int i = 2; i < 10; ++i) r.apply(op::create);
    r.apply(op::visible,9,0);
    r.apply(op::lock,9,1);
    r.apply(op::opacity,8,1);
    r.draw();
    const auto top = r.find(op::select,10).hit.id;
    int inspected = 0;
    for (int dpi = 48; dpi <= 768; ++dpi) {
        if (dpi > 240 && dpi%48) continue;
        r.dpi = dpi;
        const auto px = [dpi](int v) { return (v*dpi+48)/96; };
        for (int width : {240,320}) {
            r.area = {px(131)+7,px(35)+2,px(width),px(width == 240 ? 360 : 600)};
            r.draw();
            geometry(r);
            CHECK(r.find(op::select,10).hit.id == top);
            CHECK(text_box(r.view,u8"<1%").visible());
            const auto track = r.track();
            const auto b = track.hit.bounds;
            CHECK(b.x == r.area.x+px(32));
            const auto before = r.doc.target();
            r.click(track);
            CHECK(r.stack.layer_at(10).opacity == 32768 && r.doc.target().revision == before.revision+1);
            r.click(track,b.x);
            CHECK(!r.stack.layer_at(10).opacity);
            r.click(track,right(b)-1);
            CHECK(r.stack.layer_at(10).opacity == 65535);
            r.click(r.find(op::source));
            CHECK(text_box(r.view,u8"選択＋直下").visible());
            r.click(r.find(op::source));
            ++inspected;
        }
    }
    r.dpi = 96;
    for (const auto area : {Rect{},Rect{2,3,0,100},Rect{5,7,-3,1},Rect{-17,-2,1,1},
                            Rect{14,18,100,80},Rect{5,12,202,166},Rect{7,10,212,277}}) {
        r.area = area;
        r.draw();
        for (const auto& d : r.view.paint) CHECK(inside(area,d.bounds));
        for (const auto& c : r.view.controls) CHECK(inside(area,c.hit.bounds));
    }
    std::cout << inspected << " translated layouts, text contrast and DPI-scaled drag endpoints checked\n";
}

void equal(const Rig& a, const Rig& b) {
    CHECK(a.doc.target() == b.doc.target() && a.stack.layer_count() == b.stack.layer_count());
    CHECK(a.panel.preview() == b.panel.preview());
    CHECK(a.doc.undo_depth() == b.doc.undo_depth() && a.doc.redo_depth() == b.doc.redo_depth());
    CHECK(a.workspace.unsaved() == b.workspace.unsaved());
    for (std::size_t i = 0; i < a.stack.layer_count(); ++i) {
        const auto l = a.stack.layer_at(i), r = b.stack.layer_at(i);
        CHECK(l.id == r.id && l.visible == r.visible && l.opacity == r.opacity);
        CHECK(a.doc.locked(l.id) == b.doc.locked(r.id));
        if (l.id) CHECK(thumbnail(a.stack,l.id) == thumbnail(b.stack,r.id));
    }
    CHECK(a.view.paint.size() == b.view.paint.size() && a.view.controls.size() == b.view.controls.size());
    for (std::size_t i = 0; i < a.view.paint.size(); ++i) {
        const auto& l = a.view.paint[i];
        const auto& r = b.view.paint[i];
        CHECK(l.op == r.op && l.bounds == r.bounds && l.text == r.text && l.rgb == r.rgb);
    }
    for (std::size_t i = 0; i < a.view.controls.size(); ++i) {
        const auto& l = a.view.controls[i];
        const auto& r = b.view.controls[i];
        CHECK(l.label == r.label && l.operation == r.operation && l.selected == r.selected);
        CHECK(l.hit.id == r.hit.id && l.hit.enabled == r.hit.enabled && l.hit.bounds == r.hit.bounds);
    }
}

void examples() {
    const auto guide = assistant::parse(operation_guide());
    const auto& spec = guide.at("operations");
    const auto& fixture = guide.at("fixture");
    const auto& rect = fixture.at("rect").list();
    const auto document = fixture.at("document").u64();
    const int w = fixture.at("width").as_int(), h = fixture.at("height").as_int();
    Rig human(document,w,h), ai(document,w,h);
    for (auto r : {&human, &ai}) {
        r->area = {rect[0].as_int(),rect[1].as_int(),rect[2].as_int(),rect[3].as_int()};
        r->dpi = fixture.at("dpi").as_int();
        r->draw();
    }
    std::set<std::string> executed, rendered;
    for (const auto& example : guide.at("examples").list()) {
        for (const auto& c : human.view.controls) {
            CHECK(spec.has(c.operation) && assistant::valid_utf8(gui::bytes(c.label)));
            rendered.insert(c.operation);
        }
        const auto& arg = example.at("command");
        const auto& expected = arg.at("expected");
        const auto name = arg.at("operation").str();
        const Command cmd{name,
            {expected.at("document").u64(),expected.at("revision").u64(),expected.at("layer").u64()},
            arg.has("layer") ? arg.at("layer").u64() : 0,arg.get_int("value",0),
            Origin::Assistant,static_cast<unsigned>(guide.at("version").as_int())};
        const auto result = ai.panel.execute(ai.context,cmd);
        CHECK(result.consumed);
        if (example.has("error")) {
            CHECK(!result.changed && result.verdict == (example.at("error").str() == "Stale" ?
                  Verdict::Stale : Verdict::Invalid));
        } else {
            CHECK(result.verdict == Verdict::Ready && result.changed);
            executed.insert(name);
            if (name == op::opacity) human.click(human.track());
            else human.click(human.find(name,cmd.layer,cmd.value));
        }
        const auto& after = example.at("after").list();
        CHECK(ai.doc.target() == Target{document,after[0].u64(),after[1].u64()});
        ai.draw();
        equal(ai,human);
    }
    CHECK(executed.size() == spec.obj().size() && rendered == executed);
    std::cout << executed.size() << " operations and " << guide.at("examples").list().size()
              << " sequential JSON examples checked against rendered controls\n";
}

void edits() {
    Rig r((std::uint64_t{1}<<58)+17);
    r.draw();
    CHECK(!r.workspace.unsaved());
    const auto layer = r.find(op::select,1).hit.id;
    r.dab(10,9,4);
    const auto before = r.doc.target();
    const auto depth = r.doc.undo_depth();
    CHECK(depth == 1 && r.workspace.composite()[9*32+10] == 0);
    CHECK(r.workspace.saved(before) && !r.workspace.unsaved());
    r.click(r.find(op::create));
    CHECK(r.workspace.unsaved() && r.stack.layer_count() == 3 && r.stack.selected_id() == 2);
    CHECK(r.stack.canvas(2).tile_count() == 0 && r.stack.layer_at(2).opacity == 65535);
    CHECK(r.find(op::select,1).hit.id == layer);
    CHECK(r.workspace.saved(r.doc.target()));
    auto revision = r.doc.target().revision;
    r.click(r.find(op::visible,1));
    CHECK(r.workspace.unsaved() && r.doc.target() == Target{before.document,revision+3,2});
    CHECK(!r.stack.layer_at(1).visible && r.workspace.composite()[9*32+10] == 65535);
    const auto hidden = r.doc.target();
    CHECK(!r.run(op::visible,1,0).changed && r.doc.target() == hidden);
    r.click(r.find(op::visible,1));
    CHECK(r.stack.layer_at(1).visible && r.workspace.composite()[9*32+10] == 0);
    r.click(r.find(op::lock,1));
    CHECK(r.doc.locked(1) && !r.doc.locked(2) && r.doc.target().layer == 2);
    CHECK(r.workspace.saved(r.doc.target()));
    CHECK(r.key(r.find(op::select,1)).verdict == Verdict::Ready);
    CHECK(r.stack.selected_id() == 1 && !r.workspace.unsaved());
    CHECK(r.doc.check(r.doc.target()) == Verdict::Invalid);
    const auto denied = r.session.mapped_ink({Event::Begin,1,{29,2,65535,true}},{2,0,false});
    CHECK(denied.verdict == Verdict::Invalid && !r.doc.drawing() && !r.stack.canvas(1).alpha(29,2));
    r.draw();
    r.click(r.find(op::lock,1));
    CHECK(r.doc.check(r.doc.target()) == Verdict::Ready);
    r.click(r.track());
    CHECK(r.stack.layer_at(1).opacity == 32768 && r.workspace.composite()[9*32+10] == 32767);
    CHECK(r.doc.undo_depth() == depth);
    CHECK(r.workspace.command(gui::Undo).committed);
    r.context.target = r.doc.target();
    CHECK(!r.stack.canvas(1).alpha(10,9) && r.doc.redo_depth() == 1);
    r.apply(op::select,2);
    r.apply(op::opacity,1,32768);
    CHECK(r.doc.redo_depth() == 1);
    r.apply(op::opacity,1,65535);
    CHECK(r.doc.redo_depth() == 0 && r.stack.selected_id() == 2);
    const auto paper = r.stack.layer_at(0);
    CHECK(!paper.id && paper.opacity == 65535 && paper.visible);
}

void page_and_identity() {
    Rig r;
    for (int i = 0; i < 6; ++i) r.apply(op::create);
    r.draw();
    const auto top = r.find(op::select,7);
    const auto t = r.doc.target();
    r.click(r.find(op::page,0,1));
    CHECK(!r.panel.binding(top.hit.id));
    CHECK(r.key(top).verdict == Verdict::Invalid && r.doc.target() == t);
    const auto middle = r.find(op::select,4);
    r.click(r.find(op::page,0,2));
    CHECK(r.doc.target() == t && r.find(op::select,1).hit.bounds.y == top.hit.bounds.y);
    CHECK(r.track().label.find(u8"7") != Text::npos);
    r.click(r.find(op::lock,1));
    CHECK(r.doc.locked(1) && r.stack.selected_id() == 7);
    r.click(r.find(op::page,0,1));
    CHECK(r.find(op::select,4).hit.id == middle.hit.id);
    r.click(middle);
    CHECK(r.stack.selected_id() == 4 && r.find(op::select,4).selected);
    r.click(r.find(op::create));
    CHECK(r.find(op::select,8).selected && r.find(op::select,7).hit.id == top.hit.id);
    r.apply(op::select,1);
    r.draw();
    CHECK(r.find(op::select,1).selected);
    r.area = {60,12,320,600};
    r.draw();
    CHECK(r.find(op::select,1).selected && r.find(op::select,7).hit.id == top.hit.id);

    // A proposal is prepared and reviewed entirely in memory. Redo inserts
    // a new ID at the same position and the old control must stay retired.
    Rig history;
    auto& s = history.session;
    const auto src = history.doc.target();
    const auto job = s.prepare({src,integration::Kind::Edit,"local","test",Bounds{0,0,32,20}});
    CHECK(job && s.dispatch(job,integration::Consent::Granted));
    CHECK(s.receive(job,src,integration::Edit{{{5,5,2,65535}}}) && s.preview(job));
    CHECK(s.accept(job).committed);
    history.sync();
    const auto old = history.find(op::select,2);
    CHECK(s.undo().committed && s.redo().committed);
    history.sync();
    const auto replacement = history.find(op::select,3);
    CHECK(old.hit.bounds == replacement.hit.bounds && old.hit.id != replacement.hit.id);
    CHECK(history.key(old).verdict == Verdict::Invalid && history.stack.selected_id() == 1);
    CHECK(history.run(op::lock,2,1).verdict == Verdict::Invalid);
    history.click(replacement);
    CHECK(history.stack.selected_id() == 3 && history.stack.canvas(3).alpha(5,5));
}
} // namespace

void interaction() {
    examples();
    layouts();
    edits();
    page_and_identity();
}
} // namespace slopigment::studio::dockui::layers::tests
