// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include <limits>

namespace sprite_tests {
namespace {
struct Grid {
    Fixture& f;
    Control board;
    Rect r;
    int scale;

    explicit Grid(Fixture& f) : f(f), board(f.control(f.state().picker ? "sprite.pick" : "sprite.stroke")),
        r(board.hit.bounds), scale(r.width/f.state().width) {
        CHECK(scale > 0 && r.width == scale*f.state().width && r.height == scale*f.state().height);
    }

    Result send(EventType e, int x, int y, std::uint32_t pointer = 7) {
        return f.route(e,board.hit.id,r.x+x*scale+scale/2,r.y+y*scale+scale/2,pointer);
    }

    void stroke(std::initializer_list<std::pair<int,int>> points) {
        CHECK(points.size() > 0 && board.hit.enabled);
        for (auto it = points.begin(); it != points.end(); ++it) {
            const auto result = send(it == points.begin() ? EventType::Down : EventType::Move,it->first,it->second);
            CHECK(result.consumed && result.verdict == Verdict::Ready && f.state().captured);
        }
        const auto last = points.end()[-1];
        const auto result = send(EventType::Up,last.first,last.second);
        CHECK(result.consumed && result.verdict == Verdict::Ready && !f.state().captured);
    }
};

Result drag(Fixture& f, int from, int to, bool cancel = false) {
    const auto view = f.render();
    const auto source = find(view,"sprite.palette.select",from).hit;
    const auto dest = find(view,"sprite.palette.select",to).hit;
    const auto saved = f.doc().save();
    CHECK(f.route(EventType::Down,source.id,mid_x(source.bounds),mid_y(source.bounds)).consumed);
    CHECK(f.route(EventType::Move,source.id,mid_x(dest.bounds),mid_y(dest.bounds)).consumed);
    CHECK(contains(f.render(),from && to ? u8"色順" : u8"固定"));
    CHECK(f.doc().save() == saved);
    return f.route(cancel ? EventType::Cancel : EventType::Up,source.id,mid_x(dest.bounds),mid_y(dest.bounds));
}

void same_edits() {
    Fixture human, api;
    human.area = {318,125,480,720};
    human.dpi = 192;
    const auto match = [&] {
        CHECK(human.state() == api.state());
        CHECK(human.doc().save() == api.doc().save());
        CHECK(human.context.target == human.session.document().target());
    };
    human.click("sprite.enter");
    api.run("sprite.enter");
    human.activate("sprite.palette.select",2);
    api.run("sprite.palette.select",{2});
    Grid(human).stroke({{0,0},{13,15},{15,13}});
    api.run("sprite.stroke",{0,0,13,15,15,13});
    match();
    human.click("sprite.tab",3);
    api.run("sprite.tab",{3});
    human.click("sprite.frame.duplicate");
    api.run("sprite.frame.duplicate");
    human.click("sprite.palette.select",5);
    api.run("sprite.palette.select",{5});
    Grid(human).stroke({{10,10},{15,15}});
    api.run("sprite.stroke",{10,10,15,15});
    human.activate("sprite.frame.select",0);
    api.run("sprite.frame.select",{0});
    match();
    CHECK(drag(human,5,2).changed);
    api.run("sprite.palette.reorder",{0,1,5,2,3,4});
    match();
    human.activate("sprite.tab",1);
    api.run("sprite.tab",{1});
    human.click("sprite.palette.remap",1);
    api.run("sprite.palette.remap",{0,1,3,2,4,5});
    human.tools.foreground = color::from_srgb8({87,67,110,255});
    human.activate("sprite.palette.color");
    api.run("sprite.palette.color",{3,87,67,110});
    match();
    human.activate("sprite.tab",2);
    api.run("sprite.tab",{2});
    human.click("sprite.size.draft",1);
    api.run("sprite.size.draft",{17,16});
    human.activate("sprite.size.draft",2);
    api.run("sprite.size.draft",{17,15});
    CHECK(human.doc().width() == 16 && human.doc().height() == 16);
    human.click("sprite.resize");
    api.run("sprite.resize",{17,15});
    match();
    human.click("sprite.tab",0);
    api.run("sprite.tab",{0});
    human.click("sprite.picker");
    api.run("sprite.picker",{1});
    Grid(human).stroke({{0,0}});
    api.run("sprite.pick",{0,0});
    human.activate("sprite.cursor",1);
    api.run("sprite.cursor",{1,0});
    human.activate("sprite.stroke");
    api.run("sprite.stroke",{1,0});
    match();
    const auto depth = human.state().undo;
    for (std::size_t i = 0; i < depth; ++i) {
        human.activate("sprite.undo");
        api.run("sprite.undo");
        match();
    }
    CHECK(human.doc().tile_count() == 0 && human.doc().width() == 16 && human.doc().frames().size() == 1);
    for (std::size_t i = 0; i < depth; ++i) {
        human.click("sprite.redo");
        api.run("sprite.redo");
        match();
    }
}

void activation_equivalence() {
    std::set<std::string> invoked;
    for (int tab = -1; tab < 6; ++tab) {
        // Seed a mixed document with a nonempty Redo path. Page 5 uses
        // the eyedropper's keyboard binding on the drawing page.
        auto seed = [tab](Fixture& f) {
            if (tab < 0) return;
            f.run("sprite.enter");
            f.run("sprite.palette.select",{3});
            f.run("sprite.stroke",{1,1,2,2});
            f.run("sprite.frame.duplicate");
            f.run("sprite.stroke",{4,4});
            f.run("sprite.undo");
            f.run("sprite.tab",{tab == 5 ? 0 : tab});
            if (tab == 2) f.run("sprite.size.draft",{20,24});
            if (tab == 5) f.run("sprite.picker",{1});
        };
        Fixture source;
        seed(source);
        const auto view = source.render();
        CHECK(!source.sprite.activation(0));
        for (const auto& item : view.controls) {
            const auto cmd = source.sprite.activation(item.hit.id);
            CHECK(bool(cmd) == item.hit.enabled);
            if (!cmd) continue;
            CHECK(cmd->operation == item.operation && cmd->version == 1);
            CHECK(cmd->expected == source.context.target && cmd->sequence == source.state().sequence);
            invoked.insert(cmd->operation);
            // Repainting may release every local binding. The command owns
            // its arguments and still addresses the same logical state.
            source.render();
            Fixture by_key, by_command;
            seed(by_key);
            seed(by_command);
            by_key.render();
            const auto key = by_key.route(EventType::Activate,item.hit.id);
            const auto call = by_command.sprite.apply(by_command.context,Origin::Automation,*cmd);
            CHECK(key.verdict == Verdict::Ready && key.verdict == call.verdict && key.changed == call.changed);
            CHECK(by_key.state() == by_command.state() && by_key.doc().save() == by_command.doc().save());
            if (key.changed) CHECK(!by_key.sprite.activation(item.hit.id));
        }
    }
    const auto catalog = assistant::parse(sprite_operations_json());
    for (const auto& op : catalog.at("operations").list()) {
        const auto& id = op.at("id").str();
        CHECK(invoked.contains(id) || id == "sprite.palette.reorder");
    }
}

void transparent_lock() {
    Fixture f;
    f.click("sprite.enter");
    Grid(f).stroke({{2,3},{4,3}});
    Grid(f).stroke({{8,3},{9,3}});
    f.click("sprite.palette.select",3);
    f.click("sprite.protect");
    Grid(f).stroke({{0,3},{15,3}});
    CHECK(f.state().undo == 3);
    for (int x = 0; x < 16; ++x) CHECK(f.pixel(x,3) == ((x>=2 && x<=4) || x==8 || x==9 ? 3 : 0));
    f.activate("sprite.undo");
    CHECK(f.pixel(3,3) == 1 && f.pixel(9,3) == 1);
    Grid(f).stroke({{0,0},{8,0}});
    CHECK(f.state().undo == 2 && f.state().redo == 1);
    f.activate("sprite.redo");
    f.activate("sprite.palette.select",0);
    CHECK(!f.control("sprite.stroke").hit.enabled);
    const auto saved = f.doc().save();
    CHECK(f.apply("sprite.stroke",{0,3,15,3}).verdict == Verdict::Invalid);
    CHECK(!drag(f,0,3).changed && !drag(f,3,0).changed);
    CHECK(drag(f,1,5,true).consumed);
    CHECK(f.doc().save() == saved);
    f.activate("sprite.tab",1);
    CHECK(!f.control("sprite.palette.remap",0).hit.enabled && !f.control("sprite.palette.color").hit.enabled);
    f.activate("sprite.tab",0);
    f.click("sprite.protect");
    Grid(f).stroke({{0,3},{15,3}});
    CHECK(!f.doc().tile_count());
    f.activate("sprite.undo");
    CHECK(f.pixel(8,3) == 3);
}

void capture_and_hover() {
    Fixture f;
    f.click("sprite.enter");
    f.run("sprite.stroke",{5,5});
    f.run("sprite.undo");
    const auto saved = f.doc().save();
    const auto before = f.state();
    Grid g(f);
    for (int i = 0; i < 16; ++i) CHECK(!g.send(EventType::Move,i,0).changed);
    CHECK(!g.send(EventType::Up,3,2).changed);
    CHECK(f.state() == before && f.doc().save() == saved);
    CHECK(!f.route(EventType::Down,0,g.r.x,g.r.y).consumed);
    CHECK(f.route(EventType::Down,g.board.hit.id,right(g.r),g.r.y).verdict == Verdict::Invalid);
    CHECK(f.route(EventType::Down,g.board.hit.id,g.r.x,bottom(g.r)).verdict == Verdict::Invalid);
    CHECK(!f.state().captured);

    for (auto mode : {EventType::Cancel,EventType::Escape}) {
        CHECK(g.send(EventType::Down,0,1).changed);
        CHECK(f.doc().drawing() && f.pixel(0,1) == 1 && f.state().undo == 0);
        CHECK(g.send(EventType::Move,6,1).changed);
        CHECK(f.apply("sprite.palette.select",{5}).verdict == Verdict::Busy);
        CHECK(f.apply("sprite.undo").verdict == Verdict::Busy);
        CHECK(g.send(EventType::Move,15,1,8).verdict == Verdict::Busy);
        CHECK(g.send(EventType::Up,15,1,8).verdict == Verdict::Busy);
        CHECK(g.send(EventType::Cancel,15,1,8).verdict == Verdict::Busy);
        CHECK(g.send(EventType::Down,15,1).verdict == Verdict::Busy);
        CHECK(g.send(EventType::Activate,15,1).verdict == Verdict::Busy);
        f.origin = Origin::Automation;
        CHECK(g.send(EventType::Cancel,15,1).verdict == Verdict::Busy);
        f.origin = Origin::Human;
        CHECK(f.doc().drawing() && f.state().captured && f.pixel(15,1) == 0);
        CHECK(g.send(mode,0,0).consumed);
        CHECK(f.doc().save() == saved && f.state() == before);
    }

    CHECK(g.send(EventType::Down,0,1).changed);
    CHECK(f.route(EventType::Cancel,0,0,0,0).consumed);
    CHECK(f.doc().save() == saved && f.state() == before);
    CHECK(g.send(EventType::Down,1,2).changed);
    CHECK(f.route(EventType::Move,0,std::numeric_limits<int>::min(),std::numeric_limits<int>::max()).consumed);
    CHECK(g.send(EventType::Move,9,2).changed);
    f.render(); // a stable presentation keeps capture through provisional paint
    CHECK(f.route(EventType::Up,0,right(g.r)-1,g.r.y+2*g.scale).changed);
    CHECK(!f.state().captured && f.state().undo == 1 && !f.state().redo);
    for (int x = 0; x < 16; ++x) CHECK(f.pixel(x,2) == int(x == 1 || x >= 9));

    const auto grid = f.control("sprite.grid").hit;
    CHECK(f.route(EventType::Down,grid.id,grid.bounds.x,grid.bounds.y).consumed);
    CHECK(!f.route(EventType::Up,grid.id,right(grid.bounds),grid.bounds.y).changed);
    CHECK(f.state().grid);
    CHECK(f.route(EventType::Down,grid.id,grid.bounds.x,grid.bounds.y).consumed);
    CHECK(f.route(EventType::Cancel,0).consumed);
    CHECK(!f.route(EventType::Up,grid.id,grid.bounds.x,grid.bounds.y).changed && f.state().grid);
}

void gate_and_ink_isolation() {
    Fixture f;
    const auto begin = [&](int x) {
        CHECK(f.session.mapped_ink({Event::Begin,21,{x,3,65535,true}},{}).verdict == Verdict::Ready);
    };
    const auto finish = [&] {
        CHECK(f.session.mapped_ink({Event::End,21,{}},{}).committed);
        f.workspace.sync();
        f.context.target = f.session.document().target();
    };
    begin(2);
    CHECK(f.apply("sprite.enter").verdict == Verdict::Busy);
    CHECK(!f.control("sprite.enter").hit.enabled);
    finish();
    const auto ink = f.session.document().target();
    const auto layer = ink.layer;
    const auto before = f.session.document().layers().canvas(layer).alpha(2,3);
    CHECK(before);
    const auto tools = f.tools;
    f.click("sprite.enter");
    Grid(f).stroke({{8,9},{11,10}});
    f.activate("sprite.undo");
    f.activate("sprite.redo");
    f.run("sprite.palette.remap",{0,2,1,3,4,5});
    f.run("sprite.resize",{33,19});
    f.click("sprite.leave");
    CHECK(f.session.document().layers().canvas(layer).alpha(2,3) == before);
    CHECK(f.session.document().undo_depth() == 1 && f.session.document().target() == ink);
    CHECK(f.tools.foreground == tools.foreground && f.tools.radius_px == tools.radius_px);
    f.click("sprite.enter");
    const auto saved = f.doc().save();
    const auto state = f.state();
    Grid g(f);
    auto abandoned = [&] {
        CHECK(!f.state().captured && !f.doc().drawing());
        CHECK(f.doc().save() == saved && f.state() == state);
    };
    CHECK(g.send(EventType::Down,3,3).changed);
    f.context.busy = true;
    CHECK(g.send(EventType::Up,3,3).verdict == Verdict::Busy);
    CHECK(f.apply("sprite.leave").verdict == Verdict::Busy);
    CHECK(!f.control("sprite.undo").hit.enabled);
    f.context.busy = false;
    abandoned();

    f.render();
    CHECK(g.send(EventType::Down,3,3).changed);
    f.context.target.revision++;
    CHECK(g.send(EventType::Move,4,3).verdict == Verdict::Stale);
    CHECK(f.apply("sprite.leave").verdict == Verdict::Stale);
    f.context.target = ink;
    abandoned();

    CHECK(g.send(EventType::Down,3,3).changed);
    f.area.x += 15;
    f.render();
    abandoned();
    CHECK(!g.send(EventType::Up,3,3).changed);

    f.area.x -= 15;
    f.render();
    CHECK(g.send(EventType::Down,3,3).changed);
    begin(8);
    CHECK(g.send(EventType::Up,3,3).verdict == Verdict::Busy);
    CHECK(f.session.document().drawing());
    finish();
    abandoned();
    CHECK(f.route(EventType::Activate,g.board.hit.id).verdict == Verdict::Stale);
    const auto key = f.control("sprite.undo").hit.id;
    const auto old = f.panel->route(f.context,f.tools,{{EventType::Activate},key,Origin::Human,ink});
    CHECK(old.verdict == Verdict::Stale);
    for (auto by : {Origin::Assistant,Origin::Automation}) {
        CHECK(f.panel->route(f.context,f.tools,{{EventType::Activate},key,by,{}}).verdict == Verdict::Invalid);
        CHECK(f.sprite.apply(f.context,by,{ink,state.sequence,"sprite.undo"}).verdict == Verdict::Stale);
    }
    CHECK(f.session.create_layer(f.context.target) == Verdict::Ready);
    f.context.target = f.session.document().target();
    CHECK(f.route(EventType::Activate,key).verdict == Verdict::Stale);
    CHECK(f.session.document().layers().canvas(layer).alpha(2,3) == before);
    abandoned();

    f.workspace.sync();
    const auto ctrl = f.workspace.bounds(gui::control(desktop::Control::Canvas));
    CHECK(f.workspace.route({EventType::Down,mid_x(ctrl),mid_y(ctrl),33}).event.consumed);
    CHECK(f.workspace.captured() && f.apply("sprite.undo").verdict == Verdict::Busy);
    f.workspace.capture_lost();
    abandoned();

    integration::Session other{17,10,10};
    workbench::Workspace second{other};
    Context mismatch{f.session,second,f.session.document().target()};
    CHECK(f.sprite.apply(mismatch,Origin::Human,
                         {mismatch.target,state.sequence,"sprite.leave"}).verdict == Verdict::Invalid);
    Context switched{other,second,other.document().target()};
    CHECK(f.panel->render(switched,f.tools,f.area,f.dpi).controls.empty());
    CHECK(f.sprite.apply(switched,Origin::Human,
                         {switched.target,state.sequence,"sprite.undo"}).verdict == Verdict::Stale);
    abandoned();

    f.run("sprite.tab",{1});
    const auto item = f.control("sprite.palette.color").hit;
    CHECK(f.route(EventType::Down,item.id,mid_x(item.bounds),mid_y(item.bounds)).consumed);
    f.tools.foreground = color::from_srgb8({2,8,16,255});
    CHECK(f.route(EventType::Up,item.id,mid_x(item.bounds),mid_y(item.bounds)).verdict == Verdict::Stale);
    CHECK(!f.state().captured && f.doc().save() == saved);
    f.tools.foreground = {0,0,0,3000};
    CHECK(!f.control("sprite.palette.color").hit.enabled);
}

void resize_and_frames() {
    Fixture f;
    f.click("sprite.enter");
    Grid(f).stroke({{0,0},{15,15},{15,0}});
    f.run("sprite.frame.duplicate");
    f.run("sprite.palette.select",{2});
    Grid(f).stroke({{0,15},{15,0}});
    const auto before = f.doc().save();
    const auto samples = std::array{indices(f,0),indices(f,1)};
    f.click("sprite.tab",2);
    CHECK(!f.control("sprite.resize").hit.enabled);
    f.click("sprite.size.draft",5);
    f.click("sprite.size.draft",3);
    f.click("sprite.size.draft",0);
    CHECK(f.state().draft_width == 31 && f.state().draft_height == 33);
    CHECK(f.doc().save() == before);
    f.click("sprite.resize");
    CHECK(f.doc().width() == 31 && f.doc().height() == 33 && f.state().undo == 4);
    for (int frame = 0; frame < 2; ++frame) {
        for (int y = 0; y < 33; ++y) for (int x = 0; x < 31; ++x) {
            const int sx = (2*x+1)*16/62, sy = (2*y+1)*16/66;
            CHECK(f.pixel(x,y,frame) == samples[frame][std::size_t(sy*16+sx)]);
        }
    }
    f.click("sprite.undo");
    CHECK(f.state().draft_width == 16 && f.state().draft_height == 16);
    CHECK(indices(f,0) == samples[0] && indices(f,1) == samples[1]);
    f.click("sprite.size.draft",4);
    f.click("sprite.size.draft",6);
    CHECK(f.state().draft_width == 16 && f.state().redo == 1);
    f.click("sprite.size.draft",4);
    f.activate("sprite.tab",3);
    CHECK(f.state().draft_width == 16);
    f.activate("sprite.redo");
    f.activate("sprite.frame.select",0);
    f.click("sprite.frame.duplicate");
    CHECK(f.state().frame == 1 && indices(f,0) == indices(f,1));
    CHECK(indices(f,0) != indices(f,2));
    f.activate("sprite.frame.select",2);
    f.activate("sprite.undo");
    CHECK(f.state().frame == 0 && f.state().frames == 2);
}
} // namespace

void interactions() {
    same_edits();
    activation_equivalence();
    transparent_lock();
    capture_and_hover();
    gate_and_ink_isolation();
    resize_and_frames();
}
} // namespace sprite_tests
