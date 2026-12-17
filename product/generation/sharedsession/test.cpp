// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/fixture.hpp"
#include "product/generation/sharedsession/request.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include <array>
#include <iostream>
#include <set>

namespace exercise {
template<class F> void error(std::string_view code, F operation) {
    try { operation(); }
    catch (const assistant::Failure& e) {
        if (e.code!=code) throw std::runtime_error("expected "+std::string(code)+", got "+e.code);
        CHECK(!e.message.empty() && !e.recovery.empty());
        return;
    }
    throw std::runtime_error("operation unexpectedly succeeded");
}

Json example(Studio& studio) {
    auto args = live::lookup("live.propose")->example;
    args["ifTarget"] = studio.invoke("live.state").at("target");
    return args;
}

Json packet(Studio& studio, const Json& data) {
    return studio.pump([&] {
        const live::Budget budget{{},live::Clock::now()+3s};
        auto peer = live::connect_local(studio.copied,budget);
        CHECK(peer);
        CHECK(live::send_frame(*peer,assistant::dump(data),budget));
        const auto result = live::read_frame(*peer,budget);
        CHECK(!result.empty());
        const char ack = '.';
        CHECK(peer->write({&ack,1},budget));
        return live::parse_frame(result);
    });
}

void contracts() {
    CHECK(!live::valid_id("") && !live::valid_id("../"+std::string(29,'a')));
    CHECK(!live::valid_id(std::string(32,'A')) && live::valid_id(live::random_id()));
    CHECK(!live::listen_local("../not-allowed"));
    CHECK(!live::connect_local("../not-allowed",{{},live::Clock::now()+1s}));
    std::set<std::string_view> names;
    for (const auto& op:live::catalog()) {
        CHECK(names.insert(op.name).second && live::lookup(op.name)==&op);
        CHECK(op.input.at("additionalProperties")==Json(false) && op.output.at("additionalProperties")==Json(false));
        CHECK(live::guide().find(op.name)!=std::string::npos);
        CHECK(op.describe().at("_meta").at("example").at("args")==op.example);
    }
    CHECK(names==std::set<std::string_view>{"live.state","live.render","live.propose","live.cancel"});
    for (auto name : {"live.accept","proposal.accept","live.connect","live.dispatch","document.create","workspace.key"})
        CHECK(!live::lookup(name));
    error("input_limit",[]{ (void)live::parse_frame(std::string(live::max_frame+1,' ')); });
    const auto long_value=std::string(assistant::max_string+1,'a');
    error("input_limit",[&]{ (void)live::parse_frame(assistant::dump(Object{{"op",long_value}})); });
    error("input_limit",[&]{ (void)assistant::parse(assistant::dump(Object{{"png",long_value}})); });
    CHECK(live::parse_frame(assistant::dump(Object{{"png",long_value}})).at("png")==Json(long_value));
}

void before_display(App& app, Id id) {
    const auto actions=app.actions();
    const auto it=std::ranges::find_if(actions,[&](const auto& a){ return a.action.id==id; });
    CHECK(it!=actions.end() && !it->action.enabled);
    const auto r=app.bounds(id);
    CHECK(r.visible());
    click(app,r);
    mouse(app,A::Down,x(r),y(r));
    CHECK(!app.mouse_captured());
    (void)app.paint();
    mouse(app,A::Up,x(r),y(r),false);
}

void consent() {
    App standalone({},Presentation::Standalone);
    click(standalone,FileMenu);
    CHECK(!standalone.bounds(ShareMenu).visible() && !standalone.poll());
    CHECK(!standalone.bounds(McpMenu).visible());
    Studio studio;
    CHECK(!studio.app.poll() && !studio.app.bounds(ShareStart).visible());
    studio.menu();
    CHECK(!studio.app.poll() && !studio.app.bounds(ShareCopy).visible());
    before_display(studio.app,ShareStart);
    CHECK(!studio.app.poll());
    studio.app.key({Key::Escape});
    studio.allow();
    const auto first = studio.copied;
    studio.push(FileMenu);
    const auto* codex = studio.app.workbench()->find(McpMenu);
    CHECK(codex && !codex->action.enabled);
    studio.app.key({Key::Escape});
    const auto args = example(studio);
    CHECK(!studio.doc().undo_depth() && !studio.app.unsaved());
    Studio other;
    other.allow();
    CHECK(other.copied!=first && other.doc().target()==studio.doc().target());
    error("stale_target",[&]{ (void)other.invoke("live.propose",args); });
    CHECK(other.invoke("live.state").at("pending").null());
    other.revoke();
    studio.revoke();
    error("session_unavailable",[&]{ (void)live::call(first,"live.state",Object{}); });
    studio.allow();
    CHECK(first!=studio.copied);
    error("stale_target",[&]{ (void)studio.invoke("live.propose",args); });
    const auto active=studio.copied;
    studio.app.close_requested();
    CHECK(studio.app.exiting() && !studio.app.poll());
    error("session_unavailable",[&]{ (void)live::call(active,"live.state",Object{}); });
}

void wire_checks() {
    Studio studio;
    studio.allow();
    auto args = example(studio);
    Json request=Object{{"version",1},{"session",studio.copied},{"op","live.propose"},{"args",args}};
    auto malformed=[&](Json input, std::string_view code) {
        const auto response=packet(studio,input);
        CHECK(!response.at("ok").flag() && response.at("error").get_str("code")==code);
        CHECK(!studio.doc().undo_depth() && !studio.app.unsaved());
    };
    auto bad = request;
    bad["session"] = live::random_id();
    malformed(bad,"invalid_request");
    bad=request;
    bad["version"]=2;
    malformed(bad,"invalid_request");
    bad=request;
    bad.obj().erase("op");
    bad["extra"]="live.state";
    malformed(bad,"invalid_request");
    bad=request;
    bad["op"]="live.accept";
    malformed(bad,"unknown_operation");
    bad=request;
    bad["args"]["provider"]="unused";
    malformed(bad,"unsupported_field");
    bad=request;
    bad["args"]["ifTarget"]["document"]=2;
    malformed(bad,"stale_target");
    bad=request;
    bad["args"]["ifTarget"]["layer"]=2;
    malformed(bad,"stale_target");
    bad=request;
    bad["args"]["ifTarget"]["revision"]=1;
    malformed(bad,"stale_target");
    bad=request;
    bad["args"]["region"]["right"]=959;
    malformed(bad,"out_of_range");
    for (auto value : {"a===","X!==","AB==","aaaa\n","AAAA","data:image/png;base64,abcd","file:///never"}) {
        bad=request;
        bad["args"]["png"]=value;
        malformed(bad,"invalid_png");
    }
    const auto set_image=[&](const RgbaImage& image) {
        bad=request;
        bad["args"]["png"]=live::base64(encode_rgba_png(image));
    };
    set_image({2,2,std::vector<std::uint8_t>(16)});
    malformed(bad,"empty_image");
    set_image({2,2,{100,80,15,0, 0,0,0,0, 0,0,0,0, 1,2,3,0}});
    malformed(bad,"empty_image");
    set_image({2,2,{100,80,15,0, 200,70,30,255, 0,0,0,0, 1,2,3,0}});
    const auto decoded=live::decode(assistant::dump(bad),studio.copied);
    CHECK(decoded.image.rgba==std::vector<std::uint8_t>{0,0,0,0, 200,70,30,255, 0,0,0,0, 0,0,0,0});
    set_image({3,2,std::vector<std::uint8_t>(24,255)});
    malformed(bad,"invalid_png");
    CHECK(studio.invoke("live.state").at("pending").null());

    const auto connect=[&]{ return live::connect_local(studio.copied,{{},live::Clock::now()+2s}); };
    const auto deadline=[] { return live::Budget{{},live::Clock::now()+2s}; };
    {
        auto peer = connect();
        CHECK(peer);
        const char huge[]{char(255),char(255),char(255),char(255)};
        CHECK(peer->write(huge,deadline()));
        CHECK(live::read_frame(*peer,deadline()).empty());
    }
    {
        auto peer = connect();
        CHECK(peer && live::send_frame(*peer,assistant::dump(request),deadline()));
        // A client disconnects before the GUI serves the request.
    }
    CHECK(studio.invoke("live.state").at("pending").null());
    for (bool wrong_receipt : {false, true}) {
        studio.pump([&] {
            auto peer = connect();
            CHECK(peer && live::send_frame(*peer,assistant::dump(request),deadline()));
            const auto response = live::parse_frame(live::read_frame(*peer,deadline()));
            CHECK(response.at("ok").flag() && response.at("result").get_str("status")=="pending");
            const char wrong = '!';
            if (wrong_receipt) CHECK(peer->write({&wrong,1},deadline()));
            // Missing or wrong receipt, even after a complete reply.
        });
        CHECK(studio.invoke("live.state").at("pending").null());
    }
    {
        auto peer = connect();
        CHECK(peer && live::send_frame(*peer,assistant::dump(request),deadline()));
        const auto response=studio.pump([&]{ return live::parse_frame(live::read_frame(*peer,deadline())); });
        CHECK(response.at("ok").flag());
        studio.menu();
        const char ack = '.';
        CHECK(peer->write({&ack,1},deadline()));
        error("busy",[&]{ (void)studio.invoke("live.state"); });
        CHECK(contains(studio.app.paint(),u8"を受信しました"));
        studio.push(ShareReview);
        CHECK(studio.app.paint().images.size()==2);
        studio.push(ShareReject);
        CHECK(studio.invoke("live.state").at("pending").null());
    }
    {
        auto peer = connect();
        CHECK(peer);
        const char partial[] = {0,0,0,44,'{'};
        CHECK(peer->write(partial,deadline()));
        const auto start=live::Clock::now();
        studio.revoke();
        CHECK(live::Clock::now()-start < 1s);
        CHECK(live::read_frame(*peer,deadline()).empty());
    }
}

void interrupted_render() {
    Studio studio;
    studio.allow();
    const auto target=studio.invoke("live.state").at("target");
    const Object args{{"ifTarget",target},{"region",Object{{"left",0},{"top",0},{"right",256},{"bottom",256}}}};
    const auto data=assistant::dump(Object{{"version",1},{"session",studio.copied},{"op","live.render"},{"args",args}});
    for (std::string_view input : {"dry","zoom","stroke"}) {
        const live::Budget deadline{{},live::Clock::now()+3s};
        auto peer=live::connect_local(studio.copied,deadline);
        CHECK(peer && live::send_frame(*peer,data,deadline));
        // A maximum-size crop cannot be completed in one event turn.
        CHECK(studio.app.poll());
        studio.action(input);
        const auto reply=studio.pump([&]{ return live::parse_frame(live::read_frame(*peer,deadline)); });
        CHECK(!reply.at("ok").flag() && !reply.has("result"));
        const auto expected=input=="dry" ? "busy" : input=="zoom" ? "outside_view":"stale_target";
        CHECK(reply.at("error").get_str("code")==expected);
        const char ack = '.';
        CHECK(peer->write({&ack,1},deadline));
        if (input=="dry") studio.action("escape");
        if (input=="zoom") {
            click(studio.app,workbench::Fit);
            CHECK(studio.app.workbench()->layout().visible==studio.app.workbench()->layout().paper);
        }
    }
    CHECK(studio.doc().undo_depth()==1 && studio.invoke("live.state").at("pending").null());
    studio.revoke();
}

void competing_clients() {
    Studio studio;
    studio.allow();
    const auto args=example(studio);
    const auto send=[&] {
        try {
            return live::call(studio.copied,"live.propose",args).at("proposal").u64();
        } catch (const assistant::Failure& e) {
            if (e.code!="pending_proposal") throw;
            return std::uint64_t{};
        }
    };
    auto other=std::async(std::launch::async,send);
    const auto a=studio.pump(send);
    while (other.wait_for(1ms)!=std::future_status::ready) CHECK(studio.app.poll());
    const auto b=other.get();
    CHECK(bool(a)!=bool(b));
    const auto state=studio.invoke("live.state");
    CHECK(state.at("pending").u64()==a+b && state.at("target")==args.at("ifTarget"));
    CHECK(!studio.doc().undo_depth() && !studio.app.unsaved());
    studio.revoke();
}

void review_guards() {
    Studio studio;
    studio.allow();
    auto& app=studio.app;
    const auto& doc=studio.doc();
    const auto initial=doc.target();
    const auto args=example(studio);
    const auto propose=[&] {
        const auto reply = studio.invoke("live.propose",args);
        CHECK(reply.get_str("status")=="pending" && doc.target()==initial);
        CHECK(!doc.undo_depth() && !app.unsaved() && doc.layers().layer_count()==2);
        CHECK(studio.invoke("live.state").at("pending")==reply.at("proposal"));
        return reply.at("proposal").u64();
    };
    const auto first = propose();
    error("pending_proposal",[&]{ (void)studio.invoke("live.propose",args); });
    const auto cancel=[&](std::uint64_t id) {
        return studio.invoke("live.cancel",Object{{"proposal",id},{"ifTarget",args.at("ifTarget")}});
    };
    error("stale_proposal",[&]{ (void)cancel(first+1); });
    CHECK(cancel(first).get_str("status")=="cancelled");
    error("stale_proposal",[&]{ (void)cancel(first); });
    CHECK(propose()>first);
    studio.menu();
    studio.push(ShareReview);
    before_display(app,ShareAccept);
    CHECK(doc.target()==initial && app.page()==Page::ShareReview);
    CHECK(app.paint().images.size()==2);
    const auto r=app.bounds(ShareAccept);
    mouse(app,A::Down,x(r),y(r));
    app.capture_lost();
    mouse(app,A::Up,x(r),y(r),false);
    CHECK(doc.target()==initial && app.focus()==Back);
    app.key({Key::Enter});
    CHECK(doc.target()==initial && !doc.undo_depth());
    studio.review();
    studio.push(ShareReject);
    CHECK(doc.target()==initial && !doc.undo_depth() && !app.unsaved());
    CHECK(propose()>first);
    studio.stroke();
    CHECK(doc.target()!=initial && doc.undo_depth()==1);
    CHECK(studio.invoke("live.state").at("pending").null());
    error("stale_target",[&]{ (void)studio.invoke("live.propose",args); });
    app.key({Key::Z,true});
    error("stale_target",[&]{ (void)studio.invoke("live.propose",args); });
    auto current=example(studio);
    CHECK(studio.invoke("live.propose",current).get_str("status")=="pending");
    CHECK(!studio.invoke("live.state").at("pending").null());
    studio.review();
    studio.revoke();
    CHECK(!doc.undo_depth() && doc.redo_depth()==1 && doc.layers().layer_count()==2);
    CHECK(!app.bounds(ShareAccept).visible());
}

std::array<std::uint32_t,4> canvas_patch(App& app) {
    const auto& layout=app.workbench()->layout();
    CHECK(layout.paper.width==App::width && layout.paper.height==App::height);
    const int px=layout.paper.x+959, py=layout.paper.y+539;
    CHECK(layout.visible.contains(px,py) && layout.visible.contains(px+1,py+1));
    const auto frame=app.paint(true);
    for (const auto& bitmap : frame.images) {
        const auto b=bitmap.bounds;
        if (!b.contains(px,py) || !b.contains(px+1,py+1)) continue;
        const auto stride=std::size_t(bitmap.stride ? bitmap.stride:b.width);
        const auto i=std::size_t(py-b.y)*stride+std::size_t(px-b.x+bitmap.source_x);
        CHECK(i+stride+1<bitmap.pixels.size());
        return {bitmap.pixels[i],bitmap.pixels[i+1],bitmap.pixels[i+stride],bitmap.pixels[i+stride+1]};
    }
    throw std::runtime_error("missing Studio canvas bitmap");
}

std::array<std::uint32_t,4> preview_patch(const Frame& frame) {
    CHECK(frame.images.size()==2);
    const auto& preview=frame.images[1];
    const auto cols=std::size_t(preview.bounds.width);
    CHECK(cols>=2 && preview.pixels.size()>=cols*2);
    return {preview.pixels.front(),preview.pixels[cols-1],
            preview.pixels[preview.pixels.size()-cols],preview.pixels.back()};
}

void accept_and_history() {
    Studio studio;
    auto& app=studio.app;
    app.resize(App::minimum);
    studio.allow();
    const auto args=example(studio);
    const auto& doc=studio.doc();
    const auto before=doc.target();
    CHECK(studio.invoke("live.propose",args).get_str("status")=="pending");
    CHECK(!studio.invoke("live.state").at("pending").null());
    studio.review();
    const auto frame=app.paint(true);
    CHECK(frame.images[0].pixels.front()==0xffffff && frame.images[1].pixels.front()==0xe85020);
    const auto approved=preview_patch(frame);
    CHECK(approved[1]==0xffffff && approved[2]!=0xffffff && approved[3]==0x1eb478);
    CHECK(std::ranges::none_of(app.damage(),[](auto b){ return b.visible(); }));
    error("busy",[&]{ (void)studio.invoke("live.state"); });
    app.key({Key::Z,true});
    app.key({Key::N,true,true});
    CHECK(before==doc.target());
    studio.push(ShareAccept);
    CHECK(app.page()==Page::None && app.unsaved());
    CHECK(doc.layers().layer_count()==3 && doc.target().revision==before.revision+1);
    CHECK(doc.target().layer==before.layer && doc.undo_depth()==1 && doc.undo_layer()==2);
    CHECK(generation::layer_pixel(doc,1,959,539)==color::Rgba16{});
    CHECK(generation::layer_pixel(doc,2,960,539)==color::Rgba16{});
    CHECK(generation::layer_pixel(doc,2,959,540)==color::from_srgb8({15,110,240,128}));
    CHECK(generation::layer_pixel(doc,2,959,539)==color::from_srgb8({232,80,32,255}));
    app.resize(App::initial);
    click(app,workbench::Actual);
    CHECK(canvas_patch(app)==approved);
    const auto state=studio.invoke("live.state");
    CHECK(state.at("pending").null() && state.at("undoDepth")==Json(1));
    auto read=live::lookup("live.render")->example;
    read["ifTarget"]=state.at("target");
    const auto rendered=studio.invoke("live.render",read);
    CHECK(rendered.at("png").str().size()>60 && rendered.at("target")==state.at("target"));
    app.key({Key::Z,true});
    CHECK(!doc.undo_depth() && doc.redo_depth()==1 && doc.layers().layer_count()==2);
    CHECK(!generation::has_color(doc));
    CHECK(canvas_patch(app)==std::array{0xffffffu,0xffffffu,0xffffffu,0xffffffu});
    error("stale_target",[&]{ (void)studio.invoke("live.render",read); });
    app.key({Key::Y,true});
    CHECK(doc.undo_layer()==3 && doc.layers().layer_count()==3);
    CHECK(generation::layer_pixel(doc,3,959,539)==color::from_srgb8({232,80,32,255}));
    CHECK(canvas_patch(app)==approved);
    studio.revoke();
}

void stacked_preview() {
    Studio studio;
    auto& app=studio.app;
    click(app,workbench::Actual);
    studio.allow();
    auto add=[&](std::vector<std::uint8_t> rgba) {
        auto args=example(studio);
        args["png"]=live::base64(encode_rgba_png({2,2,std::move(rgba)}));
        const auto reply=studio.invoke("live.propose",args);
        CHECK(studio.invoke("live.state").at("pending")==reply.at("proposal"));
        studio.review();
        const auto approved=preview_patch(app.paint(true));
        studio.push(ShareAccept);
        const auto actual=canvas_patch(app);
        CHECK(actual==approved);
        return actual;
    };
    // Check linear blending over white RGBA and bare paper. Workbench
    // displays both as sRGB once the document has a color layer.
    const auto base=add({255,255,255,255, 0,0,0,0, 100,180,120,255, 70,70,70,255});
    CHECK(base[0]==base[1] && base[0]==0xffffff);
    const auto upper=add({0,0,0,128, 0,0,0,128, 0,0,0,128, 0,0,0,128});
    CHECK(upper[0]==upper[1] && upper[1]==0xbbbbbb);
    CHECK(upper[2]!=upper[0] && upper[3]!=upper[0]);
    CHECK(studio.doc().undo_depth()==2);
    studio.revoke();
}

void layer_budget() {
    Studio studio;
    studio.allow();
    for (int n=0;n<63;++n) studio.app.key({Key::N,true,true});
    const auto state=studio.invoke("live.state");
    CHECK(state.at("layerCount")==Json(64));
    Json args=Object{{"ifTarget",state.at("target")},{"region",Object{{"left",0},{"top",0},{"right",256},{"bottom",256}}}};
    error("work_limit",[&]{ (void)studio.invoke("live.render",args); });
    auto proposal=args;
    proposal["png"]=live::base64(encode_rgba_png({256,256,std::vector<std::uint8_t>(256*256*4,255)}));
    error("work_limit",[&]{ (void)studio.invoke("live.propose",proposal); });
    CHECK(studio.invoke("live.state")==state);
    args["region"]["bottom"]=1;
    CHECK(studio.invoke("live.render",args).at("height")==Json(1));
    studio.revoke();
}

void busy_and_bounds() {
    Studio studio;
    studio.allow();
    auto& app=studio.app;
    const auto args=example(studio);
    auto read=live::lookup("live.render")->example;
    read["ifTarget"]=args.at("ifTarget");
    const auto hidden_window=[&](std::string_view name, const Json& input){
        error("busy",[&]{ (void)studio.pump([&]{ return live::call(studio.copied,name,input); },false); });
    };
    hidden_window("live.state",Object{});
    hidden_window("live.render",read);
    hidden_window("live.propose",args);
    CHECK(studio.invoke("live.state").at("pending").null());
    auto occupied=[&] {
        error("busy",[&]{ (void)studio.invoke("live.state"); });
        error("busy",[&]{ (void)studio.invoke("live.propose",args); });
        error("busy",[&]{ (void)studio.invoke("live.render",read); });
    };
    for (auto input : {"dry","down","open-menu"}) {
        studio.action(input);
        CHECK(studio.doc().drawing()==(std::string_view(input)=="down"));
        occupied();
        studio.action("escape");
        CHECK(!studio.doc().drawing() && !studio.doc().undo_depth() && !app.unsaved());
    }
    const auto* workbench=app.workbench();
    for (std::size_t i=0;i<=workbench->items().size();++i) {
        const auto* item=workbench->find(workbench->focus());
        if (item && item->track.visible()) break;
        app.key({Key::F6});
    }
    app.key({Key::Right});
    CHECK(workbench->adjusting());
    occupied();
    app.key({Key::Escape});
    CHECK(!workbench->adjusting() && !studio.doc().undo_depth() && !app.unsaved());
    CHECK(studio.invoke("live.state").at("target")==args.at("ifTarget"));
    app.key({Key::P});
    CHECK(app.practicing());
    occupied();
    app.key({Key::Escape});
    app.key({Key::F8});
    CHECK(app.page()==Page::Prompt);
    occupied();
    app.key({Key::Escape});
    CHECK(app.page()==Page::None && !studio.provider_calls);
    studio.action("lock");
    CHECK(!studio.invoke("live.state").at("editable").flag());
    error("invalid_state",[&]{ (void)studio.invoke("live.propose",example(studio)); });
    studio.action("lock");
    read["ifTarget"]=studio.invoke("live.state").at("target");
    read["region"]=Object{{"left",0},{"top",0},{"right",257},{"bottom",1}};
    error("out_of_range",[&]{ (void)studio.invoke("live.render",read); });
    read["region"]["right"]=1;
    CHECK(studio.invoke("live.render",read).at("width")==Json(1));
    for (int i=0;i<8;++i) app.wheel(1);
    CHECK(studio.invoke("live.state").at("visible").at("left").as_int()>0);
    error("outside_view",[&]{ (void)studio.invoke("live.render",read); });
    studio.revoke();
}
} // namespace exercise

int main(int argc,char** argv) {
    using namespace exercise;
    try {
        if (argc==2 && std::string_view(argv[1])=="--studio") return run_studio();
#ifdef STUDIO_WORKFLOW_TEST
        if (argc==2 && std::string_view(argv[1])=="--workflow") return run_studio(true);
#endif
        CHECK(argc==1);
        contracts();
        consent();
        wire_checks();
        interrupted_render();
        competing_clients();
        review_guards();
        accept_and_history();
        stacked_preview();
        layer_budget();
        busy_and_bounds();
        std::cout<<"Studio opt-in, transport, bounds, review, undo and revocation passed\n";
    } catch (const assistant::Failure& e) {
        std::cerr<<"unexpected failure "<<e.code<<" "<<e.path<<'\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
