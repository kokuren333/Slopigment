// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include <limits>

namespace sprite_tests {
namespace {
constexpr workbench::Palette colors;

// Resolve actual opaque draw commands back to a client pixel, with the
// same one-pixel outlines used by the workbench. No font approximation.
std::uint32_t read(const View& view, int x, int y) {
    for (auto it = view.paint.rbegin(); it != view.paint.rend(); ++it) {
        const auto r = it->bounds;
        if (!r.contains(x,y)) continue;
        if (it->op == surface::Op::Outline && workbench::inset(r,1).contains(x,y)) continue;
        CHECK(it->op != surface::Op::Text);
        return it->rgb;
    }
    throw std::runtime_error("unpainted sprite pixel");
}

Rect proof_bounds(const View& view) {
    for (const auto& d : view.paint)
        if (d.op == surface::Op::Outline && d.rgb == colors.track)
            return workbench::inset(d.bounds,1);
    throw std::runtime_error("missing proof border");
}

void verify_geometry(Rect area, const View& view, int dpi, bool complete = true) {
    std::set<Id> ids;
    std::set<gui::Text> labels;
    std::vector<Rect> actions, text;
    if (complete) CHECK(!view.controls.empty() && !view.paint.empty());
    for (const auto& item : view.controls) {
        const auto r = item.hit.bounds;
        CHECK(item.hit.id && ids.insert(item.hit.id).second);
        CHECK(!item.label.empty() && labels.insert(item.label).second);
        CHECK(assistant::valid_utf8(gui::bytes(item.label)));
        CHECK(item.operation.starts_with("sprite.") && item.operation.size()>7);
        CHECK(r.visible() && intersect(area,r) == r);
        for (const auto other : actions) CHECK(!intersect(other,r).visible());
        actions.push_back(r);
        if (item.operation != "sprite.stroke" && item.operation != "sprite.pick") {
            CHECK(r.width >= (22*dpi)/96 && r.height >= (24*dpi)/96);
        }
    }
    for (const auto& d : view.paint) {
        CHECK(d.bounds.visible() && intersect(area,d.bounds) == d.bounds);
        CHECK(d.rgb <= 0xffffffu);
        if (d.op == surface::Op::Text) {
            CHECK(!d.text.empty() && assistant::valid_utf8(gui::bytes(d.text)));
            CHECK(d.bounds.height >= (10*dpi)/96);
            for (const auto other : text) CHECK(!intersect(other,d.bounds).visible());
            text.push_back(d.bounds);
        }
    }
    if (complete) {
        CHECK(!text.empty());
        for (auto r : actions) {
            CHECK(std::ranges::any_of(view.paint,[&](const auto& d) {
                return intersect(r,d.bounds) == d.bounds;
            }));
        }
    }
}

void scaled_geometry() {
    std::map<std::pair<int,std::string>,std::vector<Id>> ids;
    for (const auto dpi : {96,120,132,144,168,192,240,288,384}) {
        const auto px = [dpi](int dip) { return (dip*dpi+48)/96; };
        for (Rect area : {Rect{43,89,px(240),px(360)},Rect{551,27,px(320),px(600)}}) {
            Fixture f;
            f.area = area;
            f.dpi = dpi;
            const auto verify = [&](int tab) {
                const auto view = f.render();
                verify_geometry(area,view,dpi);
                std::map<std::string,std::vector<Id>> page;
                for (const auto& item : view.controls) page[item.operation].push_back(item.hit.id);
                for (const auto& [op,values] : page) {
                    const auto [it, inserted] = ids.emplace(std::pair{tab,op},values);
                    CHECK(inserted || it->second == values);
                }
            };
            verify(-1);
            f.click("sprite.enter");
            f.click("sprite.palette.select",4);
            const auto hit = f.control("sprite.stroke").hit;
            const int zoom = hit.bounds.width/16;
            CHECK(zoom >= px(7) && hit.bounds.height == zoom*16);
            const int x = right(hit.bounds)-1, y = bottom(hit.bounds)-1;
            CHECK(f.route(EventType::Down,hit.id,x,y).changed && f.pixel(15,15) == 4);
            CHECK(f.route(EventType::Up,0,x,y).changed);
            const auto painted = f.render();
            CHECK(read(painted,x-zoom/2,y-zoom/2) == rgb(f.doc().palette()[4]));
            CHECK(read(painted,hit.bounds.x+zoom,hit.bounds.y+zoom/2) == colors.menu);
            f.click("sprite.grid");
            CHECK(read(f.render(),hit.bounds.x+zoom,hit.bounds.y+zoom/2) != colors.menu);
            f.run("sprite.resize",{128,128});
            for (int i = 1; i < SpritePanel::max_frames; ++i) f.run("sprite.frame.duplicate");
            for (int i = 0; i < 5; ++i) {
                f.click("sprite.tab",i);
                verify(i);
                const auto view = f.render();
                CHECK(find(view,"sprite.tab",i).selected);
                CHECK(contains(view,u8"スプライト") && contains(view,u8"インクへ"));
                if (i == 0) {
                    const auto r = find(view,"sprite.stroke").hit.bounds;
                    CHECK(r.width >= 128 && r.width == r.height);
                    CHECK(f.route(EventType::Down,hit.id,r.x,r.y).changed);
                    CHECK(f.route(EventType::Up,hit.id,r.x,r.y).changed);
                    CHECK(f.pixel(0,0) == 4);
                } else if (i == 2) {
                    CHECK(contains(view,u8"高 128") && contains(view,u8"幅 128"));
                    CHECK(!find(view,"sprite.size.draft",1).hit.enabled);
                } else if (i == 3) {
                    CHECK(!find(view,"sprite.frame.duplicate").hit.enabled);
                }
            }
            f.click("sprite.proof.tile");
            const auto repeated = f.render();
            CHECK(contains(repeated,u8"上下差"));
            verify_geometry(area,repeated,dpi);
            f.click("sprite.leave");
            verify_geometry(area,f.render(),dpi);
        }
    }
}

void geometry_edges() {
    Fixture f;
    f.run("sprite.enter");
    for (const auto area : {Rect{},Rect{35,16,0,99},Rect{9,11,2,4},Rect{-257,-331,220,320},
                            Rect{55,77,125,890},Rect{45,11,234,18},Rect{271,111,235,346}}) {
        f.area = area;
        verify_geometry(area,f.render(),96,false);
    }
    f.area = {4,25,240,360};
    for (const int dpi : {-20,0,47,769,std::numeric_limits<int>::max()}) {
        f.dpi = dpi;
        const auto view = f.render();
        CHECK(view.controls.empty() && view.paint.empty());
    }
    f.dpi = 96;
    f.area = {std::numeric_limits<int>::max()-10,10,240,360};
    CHECK(f.render().paint.empty());
    f.area = {std::numeric_limits<int>::min(),0,240,360};
    CHECK(f.render().paint.empty());
    f.area = {0,0,std::numeric_limits<int>::max(),std::numeric_limits<int>::max()};
    CHECK(f.render().paint.empty());
    f.area = {4,25,240,360};
    f.run("sprite.resize",{1,1});
    verify_geometry(f.area,f.render(),96);
    f.click("sprite.stroke");
    CHECK(f.pixel(0,0) == 1);
    f.run("sprite.tab",{2});
    CHECK(!f.control("sprite.size.draft",0).hit.enabled && !f.control("sprite.size.draft",2).hit.enabled);
    f.run("sprite.tab",{4});
    f.run("sprite.proof.actual",{1});
    CHECK(proof_bounds(f.render()).width == 1);
}

void magnified_grid() {
    for (int dpi : {96,120,144,192,288}) {
        Fixture f;
        const auto px = [dpi](int n) { return (n*dpi+48)/96; };
        f.area = {92,61,px(240),px(360)};
        f.dpi = dpi;
        f.run("sprite.enter");
        f.run("sprite.resize",{128,128});
        const auto saved = f.doc().save();
        f.click("sprite.magnify");
        CHECK(f.doc().save() == saved && f.state().magnify);
        const int unit = px(10);
        for (int position : {0,64,127}) {
            f.run("sprite.cursor",{position,position});
            const auto view = f.render();
            verify_geometry(f.area,view,f.dpi);
            const auto grid = find(view,"sprite.stroke").hit;
            const auto r = grid.bounds;
            const int columns = r.width/unit, rows = r.height/unit;
            CHECK(r.width == columns*unit && r.height == rows*unit);
            CHECK(columns > 12 && rows > 8);
            CHECK(read(view,r.x+unit,r.y+unit/2) == colors.menu);
            const int left = std::clamp(position-columns/2,0,128-columns);
            const int top = std::clamp(position-rows/2,0,128-rows);
            const auto depth = f.state().undo;
            CHECK(f.route(EventType::Down,grid.id,r.x,r.y).changed);
            CHECK(f.pixel(left,top) == 1);
            CHECK(f.route(EventType::Up,grid.id,right(r)-1,bottom(r)-1).changed);
            CHECK(f.pixel(left+columns-1,top+rows-1) == 1);
            CHECK(f.state().undo == depth+1);
            CHECK(f.state().x == position && f.state().y == position);
            CHECK(read(f.render(),r.x+unit/2,r.y+unit/2) == rgb(f.doc().palette()[1]));
            f.activate("sprite.palette.select",4);
            f.activate("sprite.picker");
            const auto pick = f.control("sprite.pick").hit;
            CHECK(f.route(EventType::Down,pick.id,right(r)-1,bottom(r)-1).consumed);
            CHECK(f.route(EventType::Up,pick.id,right(r)-1,bottom(r)-1).changed);
            CHECK(f.state().selected == 1 && f.state().x == left+columns-1 && f.state().y == top+rows-1);
            CHECK(!f.state().picker && f.state().undo == depth+1);
        }
        f.activate("sprite.cursor",0);
        f.activate("sprite.palette.select",5);
        f.activate("sprite.stroke");
        CHECK(f.pixel(126,127) == 5 && f.pixel(127,127) == 1);
        f.activate("sprite.magnify");
        CHECK(!f.state().magnify && f.control("sprite.stroke").hit.bounds.width >= 128);
    }
}

void shadow_levels() {
    Fixture f;
    f.click("sprite.enter");
    for (int slot = 1; slot < 6; ++slot) {
        f.run("sprite.palette.select",{slot});
        f.run("sprite.stroke",{slot,5});
    }
    f.run("sprite.tab",{4});
    const auto check = [&] {
        const auto source = f.doc().save();
        const auto depth = f.state().undo;
        const auto stored = indices(f);
        const auto swatches = f.state().slots;
        for (int level : {0,1,2}) {
            f.click("sprite.proof.shadows",level);
            const auto view = f.render();
            const auto r = proof_bounds(view);
            const int unit = r.width/16;
            CHECK(unit > 1 && find(view,"sprite.proof.shadows",level).selected);
            std::set<std::uint32_t> different;
            for (int i = 1; i < 6; ++i) {
                const auto color = read(view,r.x+i*unit+unit/2,r.y+5*unit+unit/2);
                const int role = (i == 2 || i == 3) && level < 2 ? (level ? 3 : 4) : i;
                CHECK(color == rgb(f.doc().palette()[swatches[role]]));
                different.insert(color);
            }
            CHECK(different.size() == std::size_t(3+level));
            CHECK(indices(f) == stored && f.doc().save() == source && f.state().undo == depth);
            CHECK(f.apply("sprite.stroke",{2,5}).verdict == Verdict::Invalid);
        }
    };
    check();
    f.run("sprite.palette.reorder",{0,3,4,2,5,1});
    check(); // proof roles follow colours, independent of the slot numbers
}

void tile_edges() {
    Fixture f;
    f.run("sprite.enter");
    f.run("sprite.resize",{4,3});
    f.run("sprite.stroke",{0,0,3,0,3,2,0,2,0,0});
    f.run("sprite.palette.select",{2});
    f.run("sprite.stroke",{0,1});
    f.run("sprite.palette.select",{3});
    f.run("sprite.stroke",{3,1});
    f.run("sprite.palette.select",{5});
    f.run("sprite.stroke",{1,0});
    f.run("sprite.tab",{4});
    const auto before = f.doc().save();
    f.click("sprite.proof.tile");
    const auto proof = f.render();
    CHECK(contains(proof,u8"左右差 1/3  上下差 1/4"));
    const auto r = proof_bounds(proof);
    const int zoom = r.width/12;
    CHECK(r.height == zoom*9);
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 12; ++x) {
            const int index = f.pixel(x%4,y%3);
            if (index) CHECK(read(proof,r.x+x*zoom,r.y+y*zoom) == rgb(f.doc().palette()[index]));
        }
    }
    CHECK(f.doc().save() == before);
    f.click("sprite.proof.shadows",1);
    CHECK(contains(f.render(),u8"左右差 0/3  上下差 1/4"));
    f.click("sprite.proof.shadows",2);
    const auto color = f.doc().palette()[2];
    f.run("sprite.palette.color",{3,color.r,color.g,color.b});
    CHECK(f.pixel(0,1) != f.pixel(3,1));
    CHECK(contains(f.render(),u8"左右差 0/3  上下差 1/4"));
    f.run("sprite.undo");
    CHECK(contains(f.render(),u8"左右差 1/3  上下差 1/4"));
}

void luminance_proof() {
    Fixture f;
    f.area = {729,310,480,720};
    f.dpi = 192;
    f.run("sprite.enter");
    f.run("sprite.resize",{3,1});
    for (int i = 1; i <= 3; ++i) {
        f.run("sprite.palette.color",{i,i==1 ? 255 : 0,i==2 ? 255 : 0,i==3 ? 255 : 0});
        f.run("sprite.palette.select",{i});
        f.run("sprite.stroke",{i-1,0});
    }
    f.run("sprite.tab",{4});
    const auto before = f.doc().save();
    f.click("sprite.proof.tile");
    f.click("sprite.proof.actual");
    const auto color = f.render();
    const auto rect = proof_bounds(color);
    CHECK(rect.width == 9 && rect.height == 3);
    f.click("sprite.proof.luminance");
    const auto gray = f.render();
    CHECK(proof_bounds(gray) == rect);
    const std::array<std::uint32_t,3> expected{0x7f7f7f,0xdcdcdc,0x4c4c4c};
    for (int j = 0; j < 3; ++j) for (int i = 0; i < 9; ++i) {
        CHECK(read(color,rect.x+i,rect.y+j) == rgb(f.doc().palette()[1+i%3]));
        CHECK(read(gray,rect.x+i,rect.y+j) == expected[i%3]);
    }
    CHECK(f.doc().save() == before);
    f.click("sprite.tab",0);
    const auto edit = f.render();
    const auto board = find(edit,"sprite.stroke").hit.bounds;
    CHECK(read(edit,board.x+board.width/6,mid_y(board)) == 0xff0000u);
}
} // namespace

void rendering() {
    scaled_geometry();
    geometry_edges();
    magnified_grid();
    shadow_levels();
    tile_edges();
    luminance_proof();
}
} // namespace sprite_tests
