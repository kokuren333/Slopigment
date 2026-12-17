// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/fixture.hpp"
#include "product/generation/api.hpp"
#include <iostream>

namespace exercise {
Services Studio::services(bool simulate) {
    Services s;
#ifdef SLOPIGMENT_GENERATION_UI
    if (simulate) s=simulated_generation();
#else
    CHECK(!simulate);
#endif
    s.copy = [&](View value) { copied = bytes(value); return true; };
    s.launch = [&](aw::Submission) { ++provider_calls; return false; };
    return s;
}

void Studio::push(Id button) {
    const auto actions = app.actions();
    const auto it = std::ranges::find_if(actions,[&](const auto& a){ return a.action.id==button; });
    CHECK(it!=actions.end() && it->action.enabled && it->route);
    CHECK(it->action.bounds.visible() && it->action.bounds==app.bounds(button));
    click(app,button);
}

void Studio::menu() {
    push(FileMenu);
    push(ShareMenu);
    CHECK(app.page()==Page::Sharing && app.focus()==Back);
}
void Studio::allow() {
    menu();
    CHECK(contains(app.paint(),u8"同じ OS 利用者"));
    push(ShareStart);
    CHECK(contains(app.paint(),u8"接続 ID"));
    push(ShareCopy);
    CHECK(copied.size()==32);
    push(Back);
    CHECK(app.page()==Page::None && app.poll());
    CHECK(contains(app.paint(true),u8"共有中"));
}
void Studio::revoke() {
    if (app.page()!=Page::ShareReview) menu();
    push(ShareStop);
    CHECK(!app.poll() && app.page()==Page::None && !contains(app.paint(true),u8"共有中"));
}
void Studio::review() {
    menu();
    push(ShareReview);
    CHECK(app.page()==Page::ShareReview && app.focus()==Back);
    const auto frame = app.paint();
    CHECK(frame.images.size()==2 && contains(frame,u8"現在の原稿") && contains(frame,u8"採用後"));
}
void Studio::stroke() {
    const auto r = app.workbench()->layout().visible;
    pen(app,A::Down,x(r),y(r));
    pen(app,A::Up,x(r),y(r),0,11,false);
    CHECK(!doc().drawing());
}

Json Studio::invoke(std::string_view name, const Json& args) {
    return pump([&] { return live::call(copied,name,args); });
}

// Only this test executable has a synthetic GUI driver. Its standard input
// is independent of the live IPC path and never accepts document commands.
void Studio::action(std::string_view name) {
    const auto& doc=this->doc();
    const auto r = app.workbench()->layout().visible;
    if (name=="allow") allow();
    else if (name=="revoke") revoke();
    else if (name=="review") review();
    else if (name=="accept") push(ShareAccept);
    else if (name=="reject") push(ShareReject);
    else if (name=="stroke") stroke();
    else if (name=="dry") pen(app,A::Down,x(r),y(r),0);
    else if (name=="down") pen(app,A::Down,x(r),y(r));
    else if (name=="escape") app.key({Key::Escape});
    else if (name=="undo") app.key({Key::Z,true});
    else if (name=="redo") app.key({Key::Y,true});
    else if (name=="lock") click(app,ux::Id{ux::Part::Lock,doc.target().layer});
    else if (name=="hide") click(app,ux::Id{ux::Part::Eye,doc.layers().layer_at(doc.layers().layer_count()-1).id});
    else if (name=="zoom") app.wheel(12);
    else if (name=="open-menu") push(FileMenu);
    else if (name=="status") {}
    else throw std::runtime_error("unknown fixture input");
}

Json Studio::status() {
    (void)app.poll();
    const auto frame = app.paint(true);
    const auto& doc=this->doc();
    const auto target = doc.target();
    const auto pixel = color::to_srgb8(generation::composite(doc,959,539));
    CHECK(!provider_calls && !app.running() && !app.picker());
    Json snapshot = Object{{"revision",target.revision},{"layer",target.layer},{"layers",doc.layers().layer_count()-1},
        {"undo",doc.undo_depth()},{"redo",doc.redo_depth()},{"dirty",app.unsaved()},{"drawing",doc.drawing()},
        {"pixel",live::Array{pixel.r,pixel.g,pixel.b,pixel.a}},{"review",app.page()==Page::ShareReview},
        {"providerCalls",provider_calls}};
    if (app.page()==Page::ShareReview) {
        CHECK(frame.images.size()==2);
        snapshot["before"] = frame.images[0].pixels.front();
        snapshot["after"] = frame.images[1].pixels.front();
    }
    return snapshot;
}

int run_studio(bool workflow) {
    Studio studio(workflow);
    for (;;) {
        auto input = std::async(std::launch::async,[] {
            std::string command;
            if (!std::getline(std::cin,command)) return std::string("quit");
            if (command.ends_with('\r')) command.pop_back();
            return command;
        });
        while (input.wait_for(1ms)!=std::future_status::ready) (void)studio.app.poll();
        const auto command = input.get();
        if (command=="quit") return 0;
#ifdef STUDIO_WORKFLOW_TEST
        if (workflow) workflow_action(studio,command);
        else
#endif
            studio.action(command);
        auto state = studio.status();
        if (workflow) {
            state["document"]=studio.doc().target().document;
            state["stabilization"]=studio.app.workbench()->stabilization();
            state["sharing"]=contains(studio.app.paint(true),u8"共有中");
        }
        if (command=="allow") state["id"] = studio.copied;
        std::cout << assistant::dump(state) << '\n' << std::flush;
    }
}
} // namespace exercise
