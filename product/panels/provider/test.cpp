// SPDX-License-Identifier: Apache-2.0
#include "product/panels/provider/provider.hpp"
#include "product/panels/provider/presentation.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/tests/check.hpp"
#include "tools/assistant/json.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

#ifdef NDEBUG
#error dock_provider must run with assertions enabled
#endif

namespace {
using namespace slopigment;
using namespace slopigment::studio;
namespace aw = aiworkspace;
namespace provider = dockui::provider;
namespace checks = workbench::tests;
using A = aw::Command;
using E = surface::Event;
using surface::Rect;
using surface::Id;
using checks::x;
using checks::y;
using assistant::Json;
using assistant::parse;
using assistant::dump;

int unit(std::string_view text,int em) { return text.size() == 1 ? (em+1)/2 : em; }
int width(gui::View text,int em) {
    int w{};
    for (auto c : text) if (c < 128 || c >= 192) w += c < 128 ? (em+1)/2 : em;
    return w;
}

struct Host {
    integration::Session session{7,1920,1080};
    workbench::Workspace workspace{session};
    aw::Panel panel{session,unit,true,true};
    provider::Bridge bridge{panel};
    dockui::Tools tools{};
    dockui::Context context{session,workspace,session.document().target()};
    Rect box{37,51,320,600};
    int dpi{96};
    dockui::View view;
    const core::Document& doc = session.document();

    Host() {
        auto catalog = gui::probe::offers();
        std::ranges::reverse(catalog.models);
        CHECK(panel.catalog(catalog));
    }
    void open() {
        CHECK(panel.open({box.width,box.height,dpi}));
        render();
    }
    void render() {
        context.target = doc.target();
        view = bridge.render(context,tools,box,dpi);
        if (!panel.active()) {
            CHECK(view.paint.empty() && view.controls.empty());
            return;
        }
        const workbench::Palette colors;
        CHECK(!view.paint.empty() && view.paint.front().rgb==colors.panel);
        std::set<Id> ids;
        std::set<std::string> ops;
        for (const auto& d : view.paint) {
            CHECK(checks::inside(box,d.bounds));
            if (d.op != surface::Op::Text) continue;
            CHECK(assistant::valid_utf8(gui::bytes(d.text)));
            CHECK(width(d.text,panel.text_px()) <= d.bounds.width);
        }
        for (const auto& c : view.controls) {
            const auto a = c.hit;
            assert(a.id && ids.insert(a.id).second);
            CHECK(checks::inside(box,a.bounds) && !c.label.empty() && assistant::valid_utf8(gui::bytes(c.label)));
            CHECK(c.operation.starts_with("provider.") && ops.insert(c.operation).second);
            CHECK(std::ranges::any_of(view.paint,[&](const auto& d) {
                return (a.id == Id(A::Text) ? d.op == surface::Op::Fill && d.bounds == a.bounds :
                        d.op == surface::Op::Text && !d.text.empty() && checks::inside(a.bounds,d.bounds));
            }));
            if (a.id==Id(A::Send) || a.id==Id(A::Accept))
                CHECK(std::ranges::any_of(view.paint,[&](const auto& d) {
                    return d.op==surface::Op::Text && d.text==c.label && checks::inside(a.bounds,d.bounds);
                }));
            for (auto other : view.controls)
                if (other.hit.id != a.id) CHECK(checks::separate(a.bounds,other.hit.bounds));
        }
    }
    const dockui::Control& control(A id) const {
        for (const auto& c : view.controls) if (c.hit.id==Id(id)) return c;
        throw std::runtime_error("missing provider control "+std::to_string(Id(id)));
    }
    bool enabled(A id) const { return control(id).hit.enabled; }
    dockui::Result event(E e,A id,int u = 0,int v = 0,std::uint32_t pointer = 9,
                         Origin origin = Origin::Human) {
        return bridge.route(context,tools,{{e,u,v,pointer},Id(id),origin,context.target});
    }
    Json example(std::string_view name) const {
        const auto spec = parse(bridge.operations_json());
        CHECK(spec.at("scope")=="local" && spec.at("version")==1);
        for (const auto& item : spec.at("operations").list())
            if (item.at("op")==name) return item.at("example");
        throw std::runtime_error("missing provider example "+std::string(name));
    }
    void pointer(A id) {
        auto r = control(id).hit.bounds;
        CHECK(enabled(id));
        CHECK(event(E::Down,id,x(r),y(r)).consumed);
        render(); // repaint between press and release must retain capture
        CHECK(event(E::Up,id,x(r),y(r)).changed);
        render();
    }
    void activate(A id) {
        CHECK(enabled(id) && event(E::Activate,id).changed);
        render();
    }
    void perform(A id) {
        const auto spec = example(control(id).operation);
        provider::Grant grant{doc.target(),panel.epoch(),panel.id(),id};
        if (id == A::Send || id == A::Accept) {
            CHECK(bridge.apply(context,dump(spec)).verdict==Verdict::Invalid);
            auto wrong = grant;
            ++wrong.request;
            CHECK(bridge.apply(context,dump(spec),wrong).verdict==Verdict::Invalid);
            CHECK(event(E::Activate,id,0,0,0,Origin::Automation).verdict==Verdict::Invalid);
        }
        const auto result = bridge.apply(context,dump(spec),grant);
        CHECK(result.consumed && result.changed && result.verdict==Verdict::Ready);
        CHECK(!bridge.apply(context,dump(spec),grant).changed);
        render();
    }
    void draw(int x,int y,int pressure) {
        CHECK(session.mapped_ink({Event::Begin,1,{x,y,std::uint16_t(pressure),true}},{}).verdict==Verdict::Ready);
        CHECK(session.mapped_ink({Event::End,1,{}},{}).committed);
    }
    std::vector<std::uint16_t> pixels() {
        auto data = workspace.composite();
        return {data.begin(),data.end()};
    }
};

void geometry_and_capture() {
    Host h;
    h.open();
    CHECK(h.control(A::TextOnly).selected && h.control(A::Consult).selected && !h.enabled(A::Check));
    CHECK(h.panel.insert("視線と余白"));
    for (const auto [w,height] : {std::pair{240,360},std::pair{320,600}}) {
        for (int dpi : {96,120,144,192,288}) {
            h.dpi = dpi;
            h.box = {43,73,w*dpi/96,height*dpi/96};
            h.render();
            CHECK(h.panel.text_px() >= 12*dpi/96);
            CHECK(h.control(A::Layer).hit.bounds.height >= 26*dpi/96);
            const auto layer = h.control(A::Layer).hit.bounds;
            CHECK(!h.event(E::Move,A::Layer,x(layer),y(layer)).changed);
            CHECK(!h.event(E::Down,A::Center,x(layer),y(layer)).changed);
            CHECK(h.event(E::Down,A::Layer,x(layer),y(layer)).consumed);
            CHECK(h.event(E::Up,A::Layer,x(layer),y(layer),10).verdict == Verdict::Busy);
            CHECK(h.event(E::Cancel,A::Layer,0,0,10).verdict == Verdict::Busy);
            CHECK(h.event(E::Cancel,A::Layer,0,0,9,Origin::Automation).verdict == Verdict::Busy);
            CHECK(h.event(E::Activate,A::Edit).verdict == Verdict::Busy);
            CHECK(h.event(E::Cancel,A::Layer).consumed);
            CHECK(!h.event(E::Up,A::Layer,x(layer),y(layer)).changed);
            h.render();
            CHECK(h.control(A::TextOnly).selected && !h.doc.undo_depth());
            CHECK(h.event(E::Down,A::Layer,x(layer),y(layer)).consumed);
            CHECK(!h.event(E::Up,A::Layer,0,0).changed);
            h.render();
            CHECK(h.event(E::Down,A::Layer,x(layer),y(layer)).consumed);
            h.box.x += 7;
            h.render();
            CHECK(!h.event(E::Up,A::Layer,x(layer),y(layer)).changed);
            CHECK(h.control(A::TextOnly).selected);
            h.pointer(A::Layer);
            CHECK(!h.enabled(A::Check)); // text-only model
            h.activate(A::TextOnly);
            CHECK(h.enabled(A::Check));
        }
    }
    auto bad = h.example("provider.review");
    bad["unexpected"] = true;
    CHECK(h.bridge.apply(h.context,dump(bad)).verdict == Verdict::Invalid);
    CHECK(h.bridge.apply(h.context,"{").verdict == Verdict::Invalid);
    CHECK(h.bridge.apply(h.context,R"({"version":1,"version":1})").verdict == Verdict::Invalid);
    CHECK(!h.panel.id());
    h.context.busy = true;
    CHECK(h.event(E::Activate,A::Check).verdict==Verdict::Busy);
    h.context.busy = false;
    CHECK(h.session.create_layer(h.doc.target())==Verdict::Ready);
    CHECK(h.event(E::Activate,A::Check).verdict==Verdict::Stale);
    h.render();
    CHECK(!h.panel.id() && !h.doc.undo_depth());
    CHECK(h.panel.preedit("しせん"));
    h.render();
    CHECK(!h.enabled(A::Check) && !h.event(E::Activate,A::Check).changed);
    CHECK(!h.event(E::Cancel,A::Text,0,0,9,Origin::Automation).changed);
    CHECK(h.event(E::Escape,A::Text).changed && !h.panel.editor().composing());
    CHECK(h.panel.preedit("しせん"));
    CHECK(h.panel.commit("視線"));
    h.render();
    h.activate(A::Check);
    CHECK(h.panel.focus()==Id(A::Back) && !h.bridge.take_submission(h.context));
    while (h.enabled(A::Later)) h.activate(A::Later);
    auto r = h.control(A::Send).hit.bounds;
    CHECK(h.event(E::Down,A::Send,x(r),y(r)).consumed);
    CHECK(h.panel.catalog(gui::probe::offers(2)));
    h.render();
    CHECK(!h.event(E::Up,A::Send,x(r),y(r)).changed && !h.bridge.take_submission(h.context));
    CHECK(h.panel.page()==aw::Page::Draft && !h.panel.id());
    h.activate(A::SelectArea);
    const auto area = h.example("provider.area");
    CHECK(h.bridge.apply(h.context,dump(area)).changed);
    h.render();
    CHECK(h.control(A::SelectArea).selected);
    h.activate(A::Check);
    CHECK(aw::same(h.panel.review()->options.context.region,{0,0,96,96}));
    h.activate(A::Back);
}

void configuration_and_interruption() {
    Host h;
    h.open();
    const auto initial = parse(h.bridge.operations_json());
    const auto& catalog = initial.at("catalog");
    CHECK(catalog.at("revision")==1 && catalog.at("choices").list().size()==2);
    CHECK(catalog.at("model")=="test-text" && catalog.at("effort")=="low");
    CHECK(!catalog.at("choices").list().front().at("images").flag());
    auto select = h.example("provider.configure");
    select["args"]["model"] = "test-ink";
    select["args"]["effort"] = "high";
    auto stale = select;
    stale["args"]["revision"] = 2;
    CHECK(h.bridge.apply(h.context,dump(stale)).verdict==Verdict::Stale);
    auto invalid = select;
    invalid["args"]["effort"] = "unknown";
    CHECK(h.bridge.apply(h.context,dump(invalid)).verdict==Verdict::Invalid);
    CHECK(h.panel.offer()->id=="test-text" && h.panel.effort()=="low");
    CHECK(h.bridge.apply(h.context,dump(select)).changed);
    h.render();
    CHECK(h.panel.offer()->id=="test-ink" && h.panel.effort()=="high");
    CHECK(h.bridge.apply(h.context,dump(select)).verdict==Verdict::Stale);

    h.activate(A::SelectArea);
    auto area = h.example("provider.area");
    invalid = area;
    invalid["args"]["right"] = 1921;
    CHECK(!h.bridge.apply(h.context,dump(invalid)).changed && h.panel.selecting());
    h.draw(32,32,40000);
    h.workspace.sync();
    CHECK(!h.panel.set_area({0,0,96,96}));
    h.render();
    CHECK(!h.panel.selecting() && h.control(A::TextOnly).selected);
    CHECK(h.bridge.apply(h.context,dump(area)).verdict==Verdict::Stale);
    CHECK(h.panel.insert("陰影のバランス"));
    h.render();
    const auto field = h.control(A::Text).hit.bounds;
    const auto em = h.panel.text_px();
    const int start = field.x+em/3, top = field.y+em/3;
    CHECK(h.event(E::Down,A::Text,start,top).consumed);
    CHECK(h.event(E::Move,A::Text,start+2*em,top).changed);
    h.render();
    CHECK(h.event(E::Up,A::Text,start+2*em,top).changed);
    CHECK(h.panel.editor().selection()==aiprompt::Selection{0,6});
    h.render();
    CHECK(h.bridge.operations_json().find("陰影")==std::string::npos);
    const auto review = [&]{
        h.perform(A::Check);
        while (h.enabled(A::Later)) h.perform(A::Later);
        CHECK(h.enabled(A::Send));
    };
    review();
    const auto old = h.example("provider.send");
    const provider::Grant grant{h.doc.target(),h.panel.epoch(),h.panel.id(),A::Send};
    h.context.busy = true;
    h.render();
    CHECK(std::ranges::none_of(h.view.controls,[](const auto& c){return c.hit.enabled;}));
    CHECK(h.bridge.apply(h.context,dump(old),grant).verdict==Verdict::Busy);
    h.context.busy = false;
    h.render();
    CHECK(h.bridge.apply(h.context,dump(old),grant).verdict==Verdict::Stale);
    h.perform(A::Send);
    h.context.busy = true;
    CHECK(!h.bridge.take_submission(h.context));
    h.context.busy = false;
    const auto sent = h.bridge.take_submission(h.context);
    CHECK(sent && sent->request().alpha.empty() && !sent->request().scope.region);
    const auto id = sent->request().id;
    h.open();
    h.perform(A::Stop);
    CHECK(h.bridge.take_stop()==id && !h.bridge.take_stop());
    CHECK(!h.panel.receive({id,h.doc.target(),"中止後",{}}));
    const auto cancelled = h.panel.last_outcome();
    CHECK(cancelled && cancelled->request==id && cancelled->decision==aw::Decision::Cancelled);

    h.open();
    review();
    h.pointer(A::Send);
    h.open();
    h.pointer(A::Stop); // stop before the host took the request
    CHECK(!h.bridge.take_submission(h.context) && !h.bridge.take_stop());
    h.open();
    review();
    h.activate(A::Send);
    h.draw(64,64,17000);
    h.workspace.sync();
    h.context.target = h.doc.target();
    CHECK(!h.bridge.take_submission(h.context) && !h.panel.id());
    const auto expired = h.panel.last_outcome();
    CHECK(expired && expired->decision==aw::Decision::Stale && expired->reason==aw::Reason::DocumentChanged);
    CHECK(h.doc.undo_depth()==2 && h.doc.layers().layer_count()==2);
}

// Materialize every example from the current view. The recipe cannot supply
// a target, an approval, a fictitious reply or a reusable request ID.
void local_examples() {
    std::ifstream input(std::filesystem::path(__FILE__).parent_path()/"examples.json",std::ios::binary);
    CHECK(input);
    const auto recipe = parse(std::string(std::istreambuf_iterator<char>(input),{}));
    CHECK(recipe.at("scope")=="local" && recipe.at("version")==1);
    Host h;
    h.box = {84,41,240,360};
    h.draw(67,58,41000);
    h.workspace.sync();
    const auto before = h.pixels();
    h.open();
    int sends{},accepts{};
    for (const auto& step : recipe.at("steps").list()) {
        const auto& op = step.at("op").str();
        const bool pages = step.get_bool("whileEnabled",false);
        CHECK(!pages || op=="provider.next");
        for (unsigned i=0; !pages || h.enabled(A::Later); ++i) {
            CHECK(i < 64);
            auto call = h.example(op);
            call["args"] = step.at("args");
            provider::Grant permission{};
            if (op=="provider.send" || op=="provider.accept") {
                CHECK(!h.bridge.apply(h.context,dump(call)).changed);
                const auto c = op=="provider.send" ? A::Send : A::Accept;
                CHECK(h.enabled(c));
                permission = {h.doc.target(),h.panel.epoch(),h.panel.id(),c};
            }
            CHECK(h.bridge.apply(h.context,dump(call),permission).changed);
            h.render();
            if (op=="provider.send") {
                auto data = h.bridge.take_submission(h.context);
                CHECK(data && ++sends==1 && data->request().scope.region);
                CHECK(aw::same(*data->request().scope.region,{48,32,144,112}));
                CHECK(data->request().alpha.size()==96*80 && data->request().alpha[26*96+19]==41000);
                const auto job = aw::plan(data->request(),"test-ink","high",aw::free_topic,
                                          data->review()->text,data->line());
                const aw::Point line[]{{27,19},{51,19}};
                CHECK(job && job->line);
                const auto answer = aw::reply(*job,"水平線の候補です。",line);
                CHECK(answer && h.panel.receive(*answer) && h.pixels()==before);
                h.open();
            }
            if (op=="provider.accept") ++accepts;
            if (!pages) break;
        }
    }
    CHECK(sends==1 && accepts==1 && !h.panel.active() && h.doc.undo_depth()==2);
    CHECK(h.doc.layers().layer_count()==3 && h.pixels()!=before);
    CHECK(h.workspace.command(gui::Undo).committed && h.pixels()==before);
}

enum class Path { Mouse, Keyboard, Program };
struct Comparison {
    std::string prompt,model;
    std::vector<std::uint16_t> sent,original,preview;
    bool operator==(const Comparison&) const = default;
};

Comparison workflow(Path path) {
    Host h;
    h.box = {19,33,480,720};
    h.dpi = 192;
    h.draw(48,60,62311);
    CHECK(h.session.create_layer(h.doc.target())==Verdict::Ready);
    h.draw(76,78,45127);
    CHECK(h.session.set_opacity(h.doc.target(),32000)==Verdict::Ready);
    h.workspace.sync();
    const auto target = h.doc.target();
    const auto original = h.pixels();
    CHECK(h.doc.undo_depth()==2 && h.doc.layers().layer_count()==3);
    h.open();
    auto command = [&](A id) {
        if (path==Path::Program) h.perform(id);
        else if (path==Path::Keyboard) h.activate(id);
        else h.pointer(id);
    };
    auto insert = h.example("provider.insert");
    if (path==Path::Program) CHECK(h.bridge.apply(h.context,dump(insert)).changed);
    else CHECK(h.panel.insert(insert.at("args").at("text").str()));
    h.render();
    if (path==Path::Program) {
        auto select = h.example("provider.configure");
        select["args"]["model"] = "test-ink";
        select["args"]["effort"] = "high";
        CHECK(h.bridge.apply(h.context,dump(select)).changed);
        h.render();
    } else {
        command(A::Model);
        command(A::Effort);
    }
    command(A::Edit);
    command(A::Layer);
    command(A::Check);
    CHECK(h.panel.page()==aw::Page::Confirm && h.panel.review()->options.target==target);
    CHECK(h.panel.review()->options.effort=="high" && !h.bridge.take_submission(h.context));
    CHECK(!h.enabled(A::Send));
    while (h.enabled(A::Later)) {
        CHECK(!h.enabled(A::Send));
        command(A::Later);
    }
    command(A::Send);
    auto sent = h.bridge.take_submission(h.context);
    CHECK(sent && !h.bridge.take_submission(h.context) && !h.panel.active() && sent->line());
    const auto& req = sent->request();
    CHECK(req.scope.region && aw::same(*req.scope.region,aw::whole));
    CHECK(req.alpha.size()==1920*1080 && req.alpha[60*1920+48]==0 && req.alpha[78*1920+76]==45127);
    const auto plan = aw::plan(req,"test-ink","high",aw::free_topic,sent->review()->text,true);
    CHECK(plan);
    const aw::Point line[]{{70,78},{82,78},{90,87}};
    auto reply = aw::reply(*plan,"線の端を揃えます",line);
    CHECK(reply && h.panel.receive(*reply) && !h.panel.receive(*reply));
    h.open();
    CHECK(h.pixels()==original && !h.enabled(A::Accept));
    command(A::Comment);
    CHECK(!h.panel.preview_id() && !h.enabled(A::Accept) && h.pixels()==original);
    command(A::Comment);
    command(A::Compare);
    const auto preview = h.pixels();
    CHECK(h.panel.preview_id()==req.id && preview!=original && h.enabled(A::Accept));
    const auto stale = h.example("provider.accept");
    const provider::Grant old{target,h.panel.epoch(),req.id,A::Accept};
    command(A::Comment);
    CHECK(h.panel.preview_id() && !h.enabled(A::Accept) && h.pixels()==preview);
    CHECK(!h.event(E::Activate,A::Accept).changed && h.doc.target()==target);
    command(A::Comment);
    CHECK(h.enabled(A::Accept) && h.bridge.apply(h.context,dump(stale),old).verdict==Verdict::Stale);
    command(A::Compare);
    CHECK(!h.enabled(A::Accept) && h.pixels()==original);
    command(A::Compare);
    CHECK(h.doc.target()==target && h.doc.undo_depth()==2 && h.pixels()==preview);
    command(A::Accept);
    CHECK(!h.panel.active() && !h.event(E::Activate,A::Accept).changed);
    const auto result = h.panel.last_outcome();
    CHECK(result && result->request==req.id && result->decision==aw::Decision::Accepted);
    const auto& layers = h.doc.layers();
    CHECK(h.doc.target().layer==target.layer && h.doc.target().revision==target.revision+1);
    CHECK(h.doc.undo_depth()==3 && layers.layer_count()==4 && h.pixels()==preview);
    Canvas expected(1920,1080);
    for (const auto& d : reply->edit.dabs) expected.dab({d.x,d.y,d.alpha,true},d.radius);
    const auto& added = layers.canvas(layers.layer_at(3).id);
    for (int v=0;v<1080;++v) for (int u=0;u<1920;++u)
        CHECK(added.alpha(u,v)==expected.alpha(u,v));
    CHECK(h.workspace.command(gui::Undo).committed && h.pixels()==original);
    CHECK(layers.layer_count()==3 && h.doc.undo_depth()==2 && h.doc.redo_depth()==1);
    CHECK(h.workspace.command(gui::Redo).committed && h.pixels()==preview);
    return {sent->review()->text,req.scope.model,req.alpha,original,preview};
}

void studio_surface() {
    for (const auto viewport : {desktop::Viewport{240,360,96},{480,720,192},{320,600,96},{640,1200,192}}) {
        gui::App app;
        app.resize(viewport);
        CHECK(app.set_catalog(gui::probe::offers()));
        app.key({gui::Key::F8});
        CHECK(app.editing() && app.text(u8"輪郭を保つ"));
        const auto frame = app.paint();
        const auto& panel = app.assistant();
        CHECK(panel.viewport()==viewport && frame.left_px==panel.text_px());
        const auto expected = panel.draw(provider::colors());
        CHECK(frame.foreground.size()==frame.left_from+expected.size());
        for (std::size_t i=0;i<expected.size();++i) {
            const auto& a = frame.foreground[i+frame.left_from];
            const auto& b = expected[i];
            CHECK(checks::inside(app.layout().client,a.bounds) && a.bounds==b.bounds);
            CHECK(a.op==b.op && a.text==b.text && a.rgb==b.rgb);
        }
        auto field = app.bounds(gui::Field);
        CHECK(checks::inside(field,app.caret()));
        for (auto item : panel.actions())
            CHECK(item.bounds==app.bounds(gui::assistant_id(A(item.id))));
        gui::probe::click(app,A::Layer);
        app.key({gui::Key::Enter,true});
        CHECK(app.page()==gui::Page::Consent && !app.take_packet());
        app.key({gui::Key::Escape});
        CHECK(!app.running() && !app.session().document().undo_depth());
    }
}
} // namespace

int main() {
    try {
        geometry_and_capture();
        configuration_and_interruption();
        local_examples();
        const auto mouse = workflow(Path::Mouse);
        CHECK(mouse==workflow(Path::Keyboard));
        CHECK(mouse==workflow(Path::Program));
        studio_surface();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    } catch (const assistant::Failure& e) {
        std::cerr << e.code << '\n';
    }
    return 1;
}
