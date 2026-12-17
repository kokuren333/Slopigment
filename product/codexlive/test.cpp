// SPDX-License-Identifier: Apache-2.0
#include "product/codexlive/synthetic.hpp"
#include "platform/codex/process.hpp"
#include "platform/codex/npm.hpp"
#include "test_support.hpp"
#include <iostream>
#include <fstream>

int fixture(int,char**);

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::gui;
using namespace slopigment::studio::codex;
using namespace slopigment::studio::codex::synthetic;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
constexpr std::string_view sample_reply = "山の下に少し余白を残しましょう。";

Services wired(const std::shared_ptr<Service>& service) {
    Services services;
    connect(services,service);
    CHECK(services.discover && services.launch && services.poll && services.cancel && services.assistant_error);
    return services;
}

void npm_layouts() {
    const auto tmp = fs::temp_directory_path()/u8"ユーザー 名";
    CHECK(fs::create_directory(tmp));
    struct Cleanup { fs::path dir; ~Cleanup(){ std::error_code ec; fs::remove_all(dir,ec); } } cleanup{tmp};
    const auto scope = tmp/"node_modules"/"@openai";
    const auto main = scope/"codex";
    auto find = [&] { return native::npm_binary(main,"codex-host","target","codex"); };
    CHECK(find().empty());
    for (const auto& root : {main,scope/"codex-host",main/"node_modules"/"@openai"/"codex-host"}) {
        for (auto bin : {"codex","bin"}) {
            const auto expected = root/"vendor"/"target"/bin/"codex";
            CHECK(fs::create_directories(expected.parent_path()));
            CHECK(std::ofstream(expected).put('x'));
            CHECK(find()==expected);
        }
    }
}

void unavailable(const fs::path& self) {
    auto missing = native::with_executable(self.parent_path()/"missing-cli",2s);
    App app(wired(missing));
    CHECK(!app.poll() && missing->error()==Error::None);
    click(app,app.layout().paper);
    app.key({Key::F8});
    CHECK(app.editing() && contains(app.paint(),u8"取得中"));
    CHECK(settle(app) && !enabled(app,AI::Check) && missing->error()==Error::Missing);
    CHECK(contains(app.paint(),u8"PATH") && app.text(u8"送らない"));
    app.key({Key::Enter,true});
    CHECK(!app.running() && !missing->evidence().attempts);
    app.key({Key::Escape});
    click(app,app.layout().paper);
    CHECK(app.session().document().undo_depth()==2);

    struct Case { const char* name; Error error; View message; };
    for (auto row : {Case{"denied login",Error::Login,u8"codex login"},
                     Case{"invalid version",Error::Missing,u8"PATH"},
                     Case{"bad handshake",Error::Handshake,u8"初期化"},
                     Case{"empty list",Error::NoModels,u8"対応モデルなし"},
                     Case{"wrong id",Error::Catalog,u8"一覧を取得できません"},
                     Case{"repeated cursor",Error::Catalog,u8"一覧を取得できません"},
                     Case{"conflict",Error::Catalog,u8"一覧を取得できません"},
                     Case{"error response",Error::Catalog,u8"一覧を取得できません"},
                     Case{"slow list",Error::Cancelled,u8""}}) {
        const auto file = fs::temp_directory_path()/(row.name+self.extension().string());
        CHECK(fs::copy_file(self,file));
        struct Cleanup { fs::path file; ~Cleanup(){ std::error_code ec; fs::remove(file,ec); } } cleanup{file};
        const auto service = native::with_executable(file,4s);
        App locked(wired(service));
        locked.key({Key::F8});
        CHECK(locked.text(u8"未送信の下書き") && !enabled(locked,AI::Check));
        if (row.error == Error::Cancelled) {
            std::this_thread::sleep_for(100ms);
            locked.key({Key::Escape});
            click(locked,locked.layout().paper);
            CHECK(locked.session().document().undo_depth()==1);
            const auto t = std::chrono::steady_clock::now();
            CHECK(settle(locked) && std::chrono::steady_clock::now()-t < 2s);
        } else {
            CHECK(settle(locked) && !enabled(locked,AI::Check));
            CHECK(contains(locked.paint(),row.message) && !contains(locked.paint(),u8"private-child"));
        }
        CHECK(service->error()==row.error && !service->evidence().attempts);
        CHECK(locked.assistant().editor().catalog().models.empty());
    }
}

void draft(App& app, View text) {
    if (!app.assistant().active()) app.key({Key::F8});
    CHECK(app.editing() && settle(app));
    app.key({Key::A,true});
    CHECK(app.text(text));
}

void prepare(App& app) {
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && app.focus()==Back && !app.running());
}

bool eventually(auto ready) {
    const auto end = std::chrono::steady_clock::now()+3s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

void messages(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    App app(wired(service));
    const auto target = app.session().document().target();
    CHECK(!service->evidence().servers && !app.poll());
    struct Success { View prompt; unsigned tokens; };
    unsigned reports{};
    for (auto row : {Success{u8"分割",23}, Success{u8"全先着",23}, Success{u8"種別なし",23},
                     Success{u8"設定一致",23}, Success{u8"要約一致",23},
                     Success{u8"未指定",23}, Success{u8"優先",23}, Success{u8"先行使用量",34},
                     Success{u8"遅い使用量",45}, Success{u8"解除後使用量",56},
                     Success{u8"証拠なし",0}, Success{u8"不正使用量",0}, Success{u8"宛先不明の計数",0}}) {
        draft(app,row.prompt);
        prepare(app);
        CHECK(!contains(app.paint(),u8"送信画像"));
        CHECK(confirm(app) && settle(app));
        if (service->error()!=Error::None) std::cerr << "stage=" << error_name(service->error()) << '\n';
        CHECK(service->error()==Error::None && app.assistant().answer()==sample_reply);
        const auto e = service->evidence();
        CHECK(e.servers==1 && e.pages==2 && e.attempts==e.threads && e.consultations==e.attempts);
        if (row.tokens) ++reports;
        CHECK(e.usage_reports==reports && e.input_tokens==row.tokens && e.output_tokens==(row.tokens ? 12u : 0u));
        app.key({Key::F8});
        CHECK(app.page()==Page::Results && !enabled(app,AI::Accept));
        const auto id = app.assistant().id();
        click(app,AI::Reject);
        const auto outcome = app.assistant().last_outcome();
        CHECK(outcome && outcome->request==id && outcome->decision==aw::Decision::Rejected);
    }
    struct Failure { View prompt; Error error; };
    for (auto row : {Failure{u8"開始エラー",Error::TurnStart}, Failure{u8"応答ID",Error::TurnStart},
                     Failure{u8"全先着後エラー",Error::TurnStart}, Failure{u8"偽識別子",Error::Protocol},
                     Failure{u8"項目重複",Error::Protocol}, Failure{u8"項目違い",Error::Protocol},
                     Failure{u8"経路なし",Error::Protocol}, Failure{u8"種別矛盾",Error::Protocol},
                     Failure{u8"要約二重",Error::Protocol}, Failure{u8"要約相違",Error::Protocol},
                     Failure{u8"開始先違い",Error::Protocol}, Failure{u8"変更通知",Error::Changed},
                     Failure{u8"開始番号矛盾",Error::Protocol}, Failure{u8"本文の識別子矛盾",Error::Protocol},
                     Failure{u8"本文の設定矛盾",Error::Changed},
                     Failure{u8"別モデル",Error::Changed}, Failure{u8"別強度",Error::Changed},
                     Failure{u8"完了時変更",Error::Changed},
                     Failure{u8"未知",Error::Protocol}, Failure{u8"中間のみ",Error::NoAnswer},
                     Failure{u8"曖昧",Error::Ambiguous}, Failure{u8"二重最終",Error::Ambiguous},
                     Failure{u8"操作",Error::Disallowed}, Failure{u8"道具",Error::Disallowed},
                     Failure{u8"完了時操作",Error::Disallowed}, Failure{u8"承認",Error::Disallowed},
                     Failure{u8"再送",Error::TurnFailed}, Failure{u8"異常終了",Error::TurnFailed},
                     Failure{u8"中断終端",Error::Cancelled}, Failure{u8"未完",Error::Protocol},
                     Failure{u8"余分",Error::Schema}, Failure{u8"重複",Error::Schema},
                     Failure{u8"空白",Error::Invalid}}) {
        draft(app,row.prompt);
        prepare(app);
        const auto before = service->evidence();
        const auto id = app.assistant().id();
        CHECK(confirm(app) && settle(app));
        if (service->error()!=row.error)
            std::cerr << "expected=" << error_name(row.error) << " got=" << error_name(service->error()) << '\n';
        CHECK(service->error()==row.error && !app.running() && !app.assistant().id());
        const auto outcome = app.assistant().last_outcome();
        CHECK(outcome && outcome->request==id && outcome->decision==aw::Decision::Failed);
        CHECK(app.assistant().answer().empty() && !app.unsaved());
        CHECK(app.session().document().target()==target && app.status().find(u8"private-child")==View::npos);
        const auto e = service->evidence();
        CHECK(e.attempts==before.attempts+1 && e.threads==before.threads+1);
        CHECK(e.consultations==before.consultations && e.usage_reports==reports && !e.edits);
        CHECK(!app.poll() && fs::is_empty(fs::temp_directory_path()));
    }
}

void policies(const fs::path& self) {
    for (auto mode : {"unsafe","swapped","persist","hook","thread error","split thread","replay","dynamic","overlap"}) {
        const auto file = fs::temp_directory_path()/(std::string(mode)+self.extension().string());
        CHECK(fs::copy_file(self,file));
        struct Cleanup { fs::path file; ~Cleanup(){ std::error_code ec; fs::remove(file,ec); } } cleanup{file};
        auto service = native::with_executable(file,4s);
        App app(wired(service));
        draft(app,u8"確認");
        if (std::string_view(mode)=="replay") {
            prepare(app);
            CHECK(confirm(app) && settle(app) && service->error()==Error::None);
            app.key({Key::F8});
            click(app,AI::Reject);
            draft(app,u8"新しい相談");
        }
        const auto attempts = service->evidence().attempts;
        if (std::string_view(mode)=="overlap") {
            const auto& models = app.assistant().editor().catalog().models;
            CHECK(models.size()==2 && !models.front().accepts_images && models.back().accepts_images);
            prepare(app);
            CHECK(confirm(app) && settle(app) && service->error()==Error::None);
        } else if (std::string_view(mode)=="dynamic") {
            click(app,AI::Model);
            CHECK(app.assistant().editor().catalog().models.back().accepts_images);
            prepare(app);
            CHECK(app.plan().effort=="persistent");
            CHECK(confirm(app) && settle(app) && service->error()==Error::None);
        } else {
            prepare(app);
            CHECK(confirm(app) && settle(app));
            CHECK(service->error()==(std::string_view(mode)=="hook" ? Error::Disallowed : Error::ThreadStart));
            CHECK(service->evidence().attempts==attempts && app.assistant().answer().empty());
        }
    }
}

void transport(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    App app(wired(service));
    const auto& doc = app.session().document();
    const auto r = app.layout().paper;
    click(app,Rect{x(r)-120,y(r),1,1});
    click(app,NewLayer);
    click(app,r);
    const auto original = copy(app);
    const auto target = doc.target();
    CHECK(app.workbench() && !app.poll() && !service->evidence().pages);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Check) && app.text(u8"入力は保つ"));
    CHECK(settle(app));
    if (service->error()!=Error::None) std::cerr<<"discovery code="<<int(service->error())<<"\n";
    CHECK(service->evidence().pages==2);
    const auto& catalog = app.assistant().editor().catalog();
    CHECK(catalog.revision==1 && catalog.models.size()==2);
    CHECK(catalog.models[0].id=="paper-text" && !catalog.models[0].accepts_images);
    CHECK(catalog.models[1].id=="paper-ink" && catalog.models[1].accepts_images);
    CHECK(catalog.models[1].efforts==std::vector<std::string>{"medium","low"});
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Check) && settle(app) && service->evidence().pages==4);
    CHECK(service->evidence().servers==1);
    CHECK(catalog.revision==2 && app.input_text()=="入力は保つ");
    click(app,AI::Layer);
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"画像に未対応"));
    click(app,AI::TextOnly);
    draft(app,u8"\"$ & | \\ \n日本語記号");
    prepare(app);
    const auto shown = app.paint();
    CHECK(contains(shown,u8"画像なし") && contains(shown,u8"OpenAI") && contains(shown,u8"利用枠"));
    CHECK(!app.poll() && !service->evidence().attempts);
    click(app,AI::Back);
    CHECK(!app.poll() && !service->evidence().attempts);
    prepare(app);
    CHECK(confirm(app) && settle(app) && service->error()==Error::None);
    CHECK(service->evidence().consultations==1 && !service->evidence().installed);
    CHECK(app.assistant().answer()==sample_reply);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Compare));
    click(app,AI::Reject);
    CHECK(doc.target()==target && copy(app)==original && doc.undo_depth()==2);

    for (const auto text : {u8"重複",u8"余分",u8"空白",u8"不可視",u8"未完",u8"過大",
                           u8"異常終了",u8"操作",u8"切断",u8"偽識別子"}) {
        draft(app,text);
        prepare(app);
        const auto attempts = service->evidence().attempts;
        CHECK(confirm(app) && settle(app));
        CHECK(service->evidence().attempts==attempts+1 && service->evidence().consultations==1);
        CHECK(service->error()!=Error::None && app.assistant().answer().empty() && !app.running());
        CHECK(app.status().find(u8"private-child")==View::npos);
        CHECK(doc.target()==target && doc.undo_depth()==2);
    }
    draft(app,u8"選択層だけ・全体");
    click(app,AI::Model);
    CHECK(app.assistant().label(AI::Effort).find(u8"medium")!=View::npos);
    click(app,AI::Effort);
    click(app,AI::Edit);
    prepare(app);
    CHECK(app.plan().model=="paper-ink" && app.plan().effort=="low");
    const auto preview = app.paint().foreground;
    auto image = std::ranges::find_if(preview,[](const auto& op){return op.text==u8"送信画像";});
    CHECK(image!=preview.end() && ++image!=preview.end());
    CHECK(image->op==surface::Op::Fill && image->rgb==0xffffff);
    const auto box = image->bounds;
    bool ink{};
    for (++image; image!=preview.end() && image->op==surface::Op::Fill; ++image) {
        const auto cell = image->bounds;
        CHECK(box.contains(x(cell),y(cell)));
        // The mark on the layer below, well to the left, is not shared.
        CHECK(x(cell)>box.x+box.width*2/5);
        ink |= image->rgb!=0xffffff;
    }
    CHECK(ink);
    CHECK(confirm(app) && settle(app) && service->evidence().edits==1);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Accept));
    click(app,AI::Compare);
    CHECK(copy(app)!=original && enabled(app,AI::Accept));
    click(app,AI::Reject);
    CHECK(copy(app)==original && doc.target()==target && doc.undo_depth()==2);
    draft(app,u8"不正");
    click(app,AI::Edit);
    area(app,1);
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"22"));
    area(app);
    for (const auto text : {u8"不正",u8"小数",u8"同一点",u8"点不足"}) {
        draft(app,text);
        prepare(app);
        CHECK(confirm(app) && settle(app));
        CHECK(service->error()==(View(text)==u8"小数" ? Error::Schema : Error::Invalid));
        CHECK(!app.running() && !app.assistant().id());
        CHECK(doc.target()==target && doc.undo_depth()==2 && copy(app)==original);
    }

    draft(app,u8"遅延");
    prepare(app);
    CHECK(confirm(app) && app.poll());
    const auto cancelled = app.running();
    std::this_thread::sleep_for(80ms);
    app.key({Key::F8});
    CHECK(app.page()==Page::Running);
    click(app,AI::Stop);
    const auto t = std::chrono::steady_clock::now();
    CHECK(!app.running() && settle(app) && std::chrono::steady_clock::now()-t < 2s);
    app.reply(cancelled,target,{{{950,540,1,60000}}},u8"遅延後");
    CHECK(!app.assistant().id() && copy(app)==original);
    draft(app,u8"着筆後に配達");
    prepare(app);
    CHECK(confirm(app) && app.poll());
    // Complete the worker without delivering it to the window yet.
    for (unsigned n=0; n<100 && service->evidence().edits<2; ++n) std::this_thread::sleep_for(2ms);
    CHECK(service->evidence().edits==2);
    pen(app,A::Down,x(r)+56,y(r),0);
    CHECK(app.poll() && app.running());
    pen(app,A::Update,x(r)+57,y(r),630);
    CHECK(doc.drawing() && app.poll() && app.running());
    pen(app,A::Up,x(r)+57,y(r),0,11,false);
    CHECK(settle(app) && !app.running() && !app.assistant().id());
    CHECK(doc.target()!=target && doc.undo_depth()==3 && doc.layers().layer_count()==3);
    CHECK(app.assistant().answer().empty());
}

void timeout(const fs::path& self) {
    auto service = native::with_executable(self,1500ms);
    App app(wired(service));
    draft(app,u8"遅延");
    prepare(app);
    CHECK(confirm(app) && settle(app));
    CHECK(!app.running() && service->error()==Error::Timeout && !app.unsaved());
    app.key({Key::F8});
    CHECK(app.editing() && contains(app.paint(),u8"時間切れ"));
    CHECK(service->evidence().attempts==1);
}

void stale_catalog(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    CHECK(!service->models(0,{}).revision && service->error()==Error::Catalog);
    App app(wired(service));
    draft(app,u8"一覧更新");
    auto replacement = app.assistant().editor().catalog();
    prepare(app);
    CHECK(!app.set_catalog(replacement) && app.page()==Page::Consent);
    ++replacement.revision;
    CHECK(app.set_catalog(replacement) && app.page()==Page::Prompt);
    CHECK(!enabled(app,AI::Send) && !app.poll() && !service->evidence().attempts);
    // A UI-only catalog cannot authorize an offer the transport did not issue.
    draft(app,u8"未確認の一覧");
    prepare(app);
    CHECK(confirm(app) && settle(app) && service->error()==Error::Changed);
    CHECK(!service->evidence().attempts && !app.assistant().id());
    app.key({Key::F8});
    app.key({Key::F8});
    draft(app,u8"遅延");
    prepare(app);
    CHECK(confirm(app) && app.poll());
    const auto id = app.running();
    const auto target = app.session().document().target();
    std::this_thread::sleep_for(90ms);
    replacement = app.assistant().editor().catalog();
    ++replacement.revision;
    CHECK(app.set_catalog(replacement) && settle(app));
    CHECK(!app.running() && !app.assistant().id() && !app.unsaved());
    const auto outcome = app.assistant().last_outcome();
    CHECK(outcome && outcome->request==id && outcome->decision==aw::Decision::Stale);
    app.reply(id,target,{},u8"更新前の返答");
    CHECK(app.assistant().answer().empty() && !service->evidence().consultations);
}

void cancel_turns(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    App app(wired(service));
    for (View text : {u8"開始中止",u8"停止先着",u8"遅延",u8"停止不能",u8"停止異常",u8"停止別要求",u8"完了報告"}) {
        draft(app,text);
        prepare(app);
        const auto before = service->evidence();
        CHECK(confirm(app) && app.poll());
        const auto id = app.running();
        CHECK(eventually([&]{return service->evidence().attempts==before.attempts+1;}));
        app.key({Key::F8});
        const auto start = std::chrono::steady_clock::now();
        click(app,AI::Stop);
        CHECK(!app.running());
        const auto outcome = app.assistant().last_outcome();
        CHECK(outcome && outcome->request==id && outcome->decision==aw::Decision::Cancelled);
        click(app,app.layout().paper);
        CHECK(app.session().document().undo_depth()==before.attempts+1);
        CHECK(settle(app) && std::chrono::steady_clock::now()-start < 2s);
        const auto e = service->evidence();
        const bool bound = text!=u8"停止別要求" && text!=u8"完了報告";
        CHECK(e.interrupts==before.interrupts+unsigned(bound) && !e.consultations);
        const bool confirmed = bound && text!=u8"停止不能" && text!=u8"停止異常";
        CHECK(e.interrupted==before.interrupted+unsigned(confirmed));
        CHECK(service->error()==(confirmed ? Error::Cancelled : Error::Interrupt));
        // Workbench applies deferred notices at the next idle paint.
        CHECK(contains(app.paint(),confirmed ? u8"中止しました" : u8"未確認"));
        app.reply(id,app.session().document().target(),{},u8"期限切れ");
        CHECK(app.assistant().answer().empty() && fs::is_empty(fs::temp_directory_path()));
    }
    draft(app,u8"遅延");
    prepare(app);
    const auto before = service->evidence();
    CHECK(confirm(app) && app.poll());
    CHECK(eventually([&]{return service->evidence().attempts==before.attempts+1;}));
    const auto paper = app.layout().paper;
    pen(app,A::Down,x(paper)+60,y(paper),500);
    CHECK(app.running() && app.poll() && app.session().document().drawing());
    pen(app,A::Up,x(paper)+60,y(paper),0,11,false);
    CHECK(settle(app) && !app.running() && app.assistant().answer().empty());
    CHECK(service->evidence().interrupted==before.interrupted+1 && service->evidence().attempts==before.attempts+1);
}

void idle(const fs::path& self) {
    auto service = native::with_executable(self,4s,100ms);
    {
        App app(wired(service));
        draft(app,u8"待機後の相談");
        prepare(app);
        CHECK(eventually([]{return fs::is_empty(fs::temp_directory_path());}));
        CHECK(service->evidence().servers==1 && !service->evidence().attempts);
        CHECK(confirm(app) && settle(app) && service->error()==Error::None);
        CHECK(service->evidence().servers==2 && service->evidence().pages==4);
        CHECK(service->evidence().attempts==1 && service->evidence().consultations==1);
    }
    CHECK(eventually([]{return fs::is_empty(fs::temp_directory_path());}));
    {
        App app(wired(service));
        draft(app,u8"遅延");
        prepare(app);
        CHECK(confirm(app) && app.poll());
        CHECK(eventually([&]{return service->evidence().attempts==2;}));
    }
    CHECK(service->evidence().interrupted==1 && fs::is_empty(fs::temp_directory_path()));
}

void renewed_offers(const fs::path& self) {
    const auto root = fs::temp_directory_path();
    const auto file = root/("refresh"+self.extension().string());
    const auto flag = root/"refresh-ready";
    CHECK(fs::copy_file(self,file));
    struct Cleanup {
        fs::path file,flag;
        ~Cleanup() { std::error_code ec; fs::remove(flag,ec); fs::remove(file,ec); }
    } cleanup{file,flag};
    auto service = native::with_executable(file,4s);
    App app(wired(service));
    draft(app,u8"重複");
    prepare(app);
    CHECK(confirm(app) && settle(app) && service->error()==Error::Schema);
    // Only the second model changes on reconnect. The unchanged first
    // offer still works. Switching to the stale second one needs a reload.
    CHECK(std::ofstream(flag).put('1'));
    draft(app,u8"余白について");
    prepare(app);
    CHECK(confirm(app) && settle(app) && service->error()==Error::None);
    app.key({Key::F8});
    click(app,AI::Reject);
    draft(app,u8"もう一つの候補");
    click(app,AI::Model);
    click(app,AI::Effort);
    prepare(app);
    CHECK(app.plan().model=="paper-ink" && app.plan().effort=="low");
    CHECK(confirm(app) && settle(app) && service->error()==Error::Changed);
    CHECK(service->evidence().attempts==2 && service->evidence().threads==2);
    app.key({Key::F8});
    app.key({Key::F8});
    CHECK(settle(app) && app.assistant().editor().catalog().models.back().efforts.size()==3);
    click(app,AI::Model);
    click(app,AI::Effort);
    prepare(app);
    CHECK(confirm(app) && settle(app) && service->error()==Error::None);
    CHECK(service->evidence().attempts==3 && service->evidence().consultations==2);
}

void dark_values(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    integration::Session s(17,1920,1080);
    aw::Panel panel(s,{},true,true);
    const auto& doc = s.document();
    const auto dot = [&](int x,std::uint16_t alpha) {
        CHECK(s.mapped_ink({Event::Begin,1,{x,30,alpha,true}},{}).verdict==Verdict::Ready);
        CHECK(s.mapped_ink({Event::End,1,{}},{}).committed);
    };
    dot(150,65535);
    CHECK(s.create_layer(doc.target())==Verdict::Ready);
    dot(30,65534);
    dot(90,65533);
    CHECK(s.set_opacity(doc.target(),32768)==Verdict::Ready);
    const auto target = doc.target();
    CHECK(panel.catalog(service->models(1,{})) && panel.open({320,600,96}));
    CHECK(panel.insert("暗部の階調"));
    for (auto c : {AI::Model,AI::Effort,AI::Layer,AI::Check})
        CHECK(panel.invoke(c,0).event.invoke==Id(c));
    CHECK(panel.review() && panel.review()->options.target==target);
    const auto id = panel.id();
    while (panel.invoke(AI::Later,id).event.invoke) {}
    auto send = panel.invoke(AI::Send,id);
    CHECK(send.send && send.send->request().alpha.size()==1920*1080);
    const auto& alpha = send.send->request().alpha;
    CHECK(alpha[30*1920+30]==65534 && alpha[30*1920+90]==65533 && alpha[30*1920+150]==0);
    // The stdio peer independently reads these samples from the actual PNG.
    const auto reply = service->submit(std::move(*send.send),{});
    CHECK(reply && panel.receive(*reply) && panel.answer()==sample_reply);
    CHECK(doc.target()==target && doc.undo_depth()==3 && service->evidence().attempts==1);
}

void edits(const fs::path& self) {
    auto service = native::with_executable(self,4s);
    App app(wired(service));
    const auto& doc = app.session().document();
    click(app,app.layout().paper);
    const auto original = copy(app);
    for (auto mode : {AI::Correct,AI::Points,AI::Edit}) {
        const auto target = doc.target();
        draft(app,u8"加筆候補");
        if (mode==AI::Correct) {
            click(app,AI::Model);
            click(app,AI::Effort);
        }
        click(app,mode);
        if (mode==AI::Edit) area(app);
        else click(app,AI::Center);
        prepare(app);
        const auto frame = app.paint();
        CHECK(contains(frame,u8"送信画像") && contains(frame,u8"App Server"));
        CHECK(!app.poll() && confirm(app) && settle(app) && service->error()==Error::None);
        CHECK(doc.target()==target && doc.undo_depth()==1 && copy(app)==original);
        app.key({Key::F8});
        CHECK(!enabled(app,AI::Accept));
        click(app,AI::Compare);
        const auto proposal = copy(app);
        CHECK(proposal!=original && enabled(app,AI::Accept));
        const auto id = app.assistant().preview_id();
        click(app,AI::Comment);
        CHECK(!enabled(app,AI::Accept) && app.assistant().preview_id()==id && copy(app)==proposal);
        click(app,AI::Comment);
        CHECK(enabled(app,AI::Accept) && copy(app)==proposal);
        click(app,AI::Compare);
        CHECK(!enabled(app,AI::Accept) && copy(app)==original);
        click(app,AI::Compare);
        click(app,AI::Accept);
        const auto outcome = app.assistant().last_outcome();
        CHECK(outcome && outcome->request==id && outcome->decision==aw::Decision::Accepted);
        CHECK(doc.layers().layer_count()==3 && doc.undo_depth()==2 && copy(app)==proposal);
        app.key({Key::Z,true});
        CHECK(doc.layers().layer_count()==2 && doc.undo_depth()==1 && copy(app)==original);
        app.key({Key::Y,true});
        CHECK(doc.layers().layer_count()==3 && copy(app)==proposal);
        app.key({Key::Z,true});
        CHECK(copy(app)==original);
    }
    CHECK(service->evidence().edits==3 && service->evidence().servers==1);
}

void protocol(const fs::path& self) {
    CHECK(fs::temp_directory_path().filename()=="codex-rpc-temp" ||
          fs::temp_directory_path().lexically_normal().parent_path().filename()=="codex-rpc-temp");
    CHECK(fs::is_empty(fs::temp_directory_path()));
    messages(self);
    policies(self);
    cancel_turns(self);
    renewed_offers(self);
    edits(self);
    idle(self);
    CHECK(fs::is_empty(fs::temp_directory_path()));
}

void offline(const fs::path& self) {
    CHECK(fs::temp_directory_path().lexically_normal().parent_path().filename()=="codex-test-temp" ||
          fs::temp_directory_path().filename()=="codex-test-temp");
    CHECK(fs::is_empty(fs::temp_directory_path()));
    static_assert(valid_routes(routes) && complete_commands(routes));
    CHECK(std::ranges::any_of(routes,[](const Route& route) {
        return route.button==ApplyInk && route.source=="preview.applyInk" && route.operation.empty();
    }));
    npm_layouts();
    unavailable(self);
    transport(self);
    stale_catalog(self);
    dark_values(self);
    timeout(self);
    auto fixture = native::with_executable(self,4s);
    std::size_t count{};
    CHECK(exercise(fixture,count)==no_evidence && count==2);
    const auto result = fixture->evidence();
    CHECK(!result.installed && result.attempts==2 && result.consultations==1 && result.edits==1);
    CHECK(result.servers==1 && result.threads==2 && result.usage_reports==2);
    fixture.reset();
    CHECK(fs::is_empty(fs::temp_directory_path()));
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--protocol") {
            protocol(std::filesystem::absolute(argv[0]));
            return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--offline") {
            offline(std::filesystem::absolute(argv[0]));
            return 0;
        }
        return argc>1 ? fixture(argc,argv) : 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    } catch (...) { return 1; }
}
