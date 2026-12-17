// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include "platform/codex/process.hpp"
#include <chrono>
#include <climits>
#include <iostream>
#include <thread>

namespace paint_test {
namespace {
using namespace std::chrono_literals;
using creative::Job;
using creative::paint;
using generation::Reply;
using gui::RgbaImage;
constexpr string_view submitted = "VLSIMHQT", released = "VLSIMHQTU";
constexpr string_view prompt = "羽の線に青い光を加えてください。\n細い線を残す \"&$|\\";
constexpr string_view detail = R"({"strokes":[
    {"color":{"r":255,"g":0,"b":0,"a":255},"width":2,"points":[
        {"x":3,"y":6,"pressure":16384},{"x":29,"y":6,"pressure":65535}]},
    {"color":{"r":0,"g":0,"b":255,"a":128},"width":4,"points":[
        {"x":29,"y":2,"pressure":65535},{"x":29,"y":16,"pressure":65535}]},
    {"color":{"r":0,"g":255,"b":0,"a":255},"width":6,"points":[{"x":0,"y":22,"pressure":65535}]}
]})";

Job job() {
    return {{{91827364,0,1},{53,40,90,63},string(prompt),string(model),string(effort),true},
            creative::Mode::Paint,101,83,{},{}};
}
Object point(int x, int y, int p=65535) {
    return {{"x",x},{"y",y},{"pressure",p}};
}
Object path(Array points, int width=2) {
    return {{"width",width},{"color",Object{{"r",255},{"g",0},{"b",0},{"a",255}}},
            {"points",std::move(points)}};
}
string answer(Array strokes) { return assistant::dump(Object{{"strokes",std::move(strokes)}}); }

void rejected(const Reply& reply, string_view reason={}) {
    CHECK(!reply.error.empty() && reply.image.rgba.empty() && !reply.image.width && !reply.image.height);
    CHECK(reply.error.find(reason)!=string::npos);
    for (const auto secret : {prompt,model,effort,string_view("private"),string_view("paint-test-temp")})
        CHECK(reply.error.find(secret)==string::npos);
}
color::Srgba8 pixel(const RgbaImage& image, int x, int y) {
    const auto i = std::size_t(y*image.width+x)*4;
    const auto& b = image.rgba;
    return {b.at(i),b.at(i+1),b.at(i+2),b.at(i+3)};
}

// The fixture and its two control files exist only in the CTest directory.
// Refuse to exercise the public worker if discovery can pick another binary.
struct Offline {
    fs::path dir = fs::temp_directory_path().lexically_normal();
    fs::path peer;

    explicit Offline(const fs::path& self) {
        if (dir.filename().empty()) dir = dir.parent_path();
        CHECK(dir.filename()=="paint-test-temp" && fs::is_empty(dir));
        peer = dir/"codex";
        peer.replace_extension(self.extension());
        CHECK(fs::copy_file(self,peer));
        CHECK(fs::equivalent(codex::native::executable(),peer));
    }
    ~Offline() {
        std::error_code ec;
        for (const auto& f : {peer,dir/"scenario",dir/"events"}) fs::remove(f,ec);
    }
    string trace() const { return read(dir/"events"); }
    void setup(const Job& j, string_view response, string_view mode) const {
        Array images;
        const auto expect = [&](string name, const RgbaImage& image) {
            Array bytes;
            for (std::size_t i=0; i<image.rgba.size(); ++i)
                bytes.emplace_back(image.rgba[i|3] ? image.rgba[i] : 0);
            images.emplace_back(Object{{"name",name},{"w",image.width},{"h",image.height},
                                       {"rgba",std::move(bytes)}});
        };
        if (j.context) expect("crop.png",*j.context);
        for (std::size_t i=0; i<j.references.size(); ++i)
            expect("reference-"+std::to_string(i+1)+".png",j.references[i]);
        const auto [l,t,r,b] = j.request.region;
        const Object spec{{"mode",mode},{"answer",response},{"prompt",j.request.prompt},
                          {"width",r-l},{"height",b-t},{"crop",bool(j.context)},{"images",std::move(images)}};
        CHECK(std::ofstream(dir/"scenario",std::ios::binary)<<assistant::dump(spec));
        fs::remove(dir/"events");
    }
    Reply run(const Job& j, string_view response=detail, string_view mode="normal",
              string_view events=released) const {
        setup(j,response,mode);
        auto reply = paint(j,{});
        if (trace()!=events)
            std::cerr << "Scenario " << mode << " trace " << trace() << ", " << reply.error << '\n';
        CHECK(trace()==events);
        CHECK(std::distance(fs::directory_iterator(dir),fs::directory_iterator{})==3);
        return reply;
    }
};

void before_launch(const Offline& fake) {
    std::stop_source source;
    source.request_stop();
    rejected(paint(job(),source.get_token()),"中止");
    const auto invalid = [](auto change) {
        auto j = job();
        change(j);
        rejected(paint(j,{}),"依頼文");
    };
    invalid([](Job& j) { j.mode=creative::Mode::Retouch; });
    invalid([](Job& j) { j.request.target.layer=0; });
    invalid([](Job& j) { j.request.target.document=0; });
    invalid([](Job& j) { j.request.model="--bad"; });
    invalid([](Job& j) { j.request.effort="low\nhigh"; });
    invalid([](Job& j) { j.width=INT_MAX; });
    invalid([](Job& j) { j.height=0; });
    for (const auto region : {slopigment::Bounds{},slopigment::Bounds{INT_MIN,0,INT_MAX,3},
                             slopigment::Bounds{2,1,1,4},slopigment::Bounds{1,-1,4,3},
                             slopigment::Bounds{1,1,102,3},slopigment::Bounds{1,1,4,84}})
        invalid([=](Job& j) { j.request.region=region; });
    invalid([](Job& j) { j.width=j.height=32768; j.request.region={0,0,32768,32768}; });
    for (const auto& text : {string{},string(" \n　"),string("\xc0\x80"),string("x\0y",3),
                             string("x\r\ny"),string(16385,'a')})
        invalid([&](Job& j) { j.request.prompt=text; });
    invalid([](Job& j) { j.context=RgbaImage{1,1,{1,2,3,4}}; });
    invalid([](Job& j) { j.context=RgbaImage{37,23,{1,2,3,4}}; });
    invalid([](Job& j) { j.references.assign(4,{1,1,{1,2,3,4}}); });
    invalid([](Job& j) { j.references.push_back({INT_MAX,INT_MAX,{}}); });
    invalid([](Job& j) { j.references.push_back({1,1,{1,2,3}}); });
    CHECK(fake.trace().empty());
}

void hand_drawn(const Offline& fake) {
    auto j = job();
    integration::Session session(j.request.target.document,j.width,j.height);
    const auto& doc = session.document();
    CHECK(session.mapped_ink({Event::Begin,7,{58,58,65535,true}},{2}).verdict==Verdict::Ready);
    CHECK(session.mapped_ink({Event::Move,7,{74,48,38000,true}},{2}).verdict==Verdict::Ready);
    CHECK(session.mapped_ink({Event::End,7,{}},{}).committed);
    j.request.target=doc.target();
    const auto [l,t,r,b] = j.request.region;
    j.context.emplace(RgbaImage{r-l,b-t,{}});
    std::vector<color::Rgba16> original;
    for (int y=0; y<j.height; ++y) for (int x=0; x<j.width; ++x) {
        const auto c = generation::composite(doc,x,y);
        original.push_back(c);
        if (x>=l && x<r && y>=t && y<b) {
            const auto s = color::to_srgb8(c);
            j.context->rgba.insert(j.context->rgba.end(),{s.r,s.g,s.b,s.a});
        }
    }
    j.references={{2,1,{90,60,70,0,17,39,75,128}},{1,1,{12,30,250,255}},{1,1,{96,10,54,127}}};
    const auto context = j.context->rgba;
    auto result = fake.run(j);
    CHECK(result.error.empty() && doc.target()==j.request.target && doc.undo_depth()==1);
    CHECK(j.context->rgba==context && j.references[0].rgba[0]==90);
    const auto& image = result.image;
    CHECK(image.width==37 && image.height==23 && image.rgba.size()==37*23*4);
    CHECK(pixel(image,5,18)==color::Srgba8{} && pixel(*j.context,5,18).r==0);
    CHECK(pixel(image,3,6)==color::Srgba8{255,0,0,64});
    CHECK(pixel(image,16,6)==color::Srgba8{255,0,0,159});
    CHECK(pixel(image,29,12)==color::Srgba8{0,0,255,128});
    CHECK(pixel(image,29,6)==color::to_srgb8(color::source_over({0,0,32896,32896},{65535,0,0,65535})));
    CHECK(pixel(image,30,12).a==128 && pixel(image,32,12).a==0);
    CHECK(pixel(image,0,22)==color::Srgba8{0,255,0,255});
    CHECK(fake.run(j).image.rgba==image.rgba);

    // Exercise real Studio adoption separately, retaining the original hand-drawn layer.
    const generation::Placement placement{j.request.target,l,t,image};
    CHECK(generation::accept(session,placement).committed && doc.undo_depth()==2);
    CHECK(generation::accept(session,placement).verdict==Verdict::Stale);
    const auto layer = *doc.undo_layer();
    for (int y=0; y<j.height; ++y) for (int x=0; x<j.width; ++x) {
        const auto base = original[std::size_t(y*j.width+x)];
        const auto src = (x>=l && x<r && y>=t && y<b) ?
            color::from_srgb8(pixel(image,x-l,y-t)) : color::Rgba16{};
        CHECK(generation::layer_pixel(doc,layer,x,y)==src);
        CHECK(generation::composite(doc,x,y)==color::source_over(src,base));
    }
    CHECK(session.undo().committed && doc.undo_depth()==1);
    for (int y=0; y<j.height; ++y) for (int x=0; x<j.width; ++x)
        CHECK(generation::composite(doc,x,y)==original[std::size_t(y*j.width+x)]);
    CHECK(session.redo().committed);
}

void blank(const Offline& fake) {
    auto j = job();
    j.request.prompt="白紙に濃淡の違う赤い点を描く";
    j.request.transparent=false;
    const auto response = answer({path({point(2,3),point(18,3,0),point(31,3,32768)})});
    auto result = fake.run(j,response,"text-only");
    CHECK(result.error.empty() && pixel(result.image,2,3).a==255 && pixel(result.image,31,3).a==128);
    CHECK(pixel(result.image,15,3)==color::Srgba8{});
    j.references.push_back({1,1,{25,60,90,255}});
    CHECK(fake.run(j,response).image.rgba==result.image.rgba);
    j.references.push_back({1,1,{25,90,60,255}});
    CHECK(fake.run(j,response).image.rgba==result.image.rgba);
    j.references.clear();
    j.width=j.height=32768;
    j.request.region={32767,32767,32768,32768};
    auto one = fake.run(j,answer({path({point(0,0)},128)}));
    CHECK(one.image.width==1 && one.image.height==1 && pixel(one.image,0,0)==color::Srgba8{255,0,0,255});

    // Cross tile and packet boundaries and retrace the same path. Coverage
    // must be stable at every join.
    j.request.region={4,7,1030,8};
    auto line = fake.run(j,answer({path({point(1025,0,32768),point(0,0,32768),point(1025,0,32768)})}));
    CHECK(line.error.empty() && line.image.width==1026 && line.image.height==1);
    for (int x=0; x<1026; ++x) CHECK(pixel(line.image,x,0)==color::Srgba8{255,0,0,128});
}

void malformed(const Offline& fake) {
    auto j = job();
    const auto good = path({point(2,3)});
    for (const auto bad : {"", "{}", "private()", "{\"strokes\":[]}", "{\"strokes\":[],\"strokes\":[]}",
                           "{\"png\":\"private\"}", "{\"strokes\":[],\"script\":\"private\"}", "{} trailing"})
        rejected(fake.run(j,bad));
    for (auto bad : {path({}),path({point(-1,0)}),path({point(37,0)}),path({point(0,23)}),
                     path({point(0,-1)}),path({point(2,1,-1)}),path({point(2,1,65536)}),
                     path({point(3,3)},0),path({point(3,3)},129),path(Array(129,point(3,3)))})
        rejected(fake.run(j,answer({good,bad})));
    for (const auto& bad : {Json(-1),Json(256),Json("255"),Json(true),Json(nullptr),
                            assistant::parse("1.5"),assistant::parse("18446744073709551616")}) {
        auto stroke = good;
        stroke["color"]["b"]=bad;
        rejected(fake.run(j,answer({good,stroke})));
    }
    auto stroke = good;
    stroke["points"].list()[0]["code"]="private";
    rejected(fake.run(j,answer({good,stroke})));
    stroke = good;
    stroke["color"]["a"]=0;
    rejected(fake.run(j,answer({stroke})));
    stroke = good;
    stroke["points"].list()[0].obj().erase("pressure");
    rejected(fake.run(j,answer({good,stroke})));
    rejected(fake.run(j,answer(Array(129,good))));
    Array too_many(8,path(Array(128,point(2,3))));
    too_many.emplace_back(good);
    rejected(fake.run(j,answer(too_many)),"上限");

    j.width=32768;
    j.request.region={0,0,32768,1};
    rejected(fake.run(j,answer({path({point(1,0)}),path({point(0,0),point(32767,0)},128)})),"上限");
    rejected(fake.run(j,answer({path({point(0,0),point(32767,0),point(0,0),point(10,0)})})),"上限");
    // A single line straddles two complete rows of 512 tiles. The next dot
    // exceeds the surface budget, so even the first line must be discarded.
    j.height=192;
    j.request.region={0,0,32768,192};
    rejected(fake.run(j,answer({path({point(0,63),point(32767,63)}),path({point(4,140)})})),"上限");

    j=job();
    rejected(fake.run(j,answer({path({point(3,4,0)})})),"筆跡");
    rejected(fake.run(j,answer({path({point(3,4,1)})})),"筆跡");
    j.context.emplace(RgbaImage{37,23,std::vector<std::uint8_t>(37*23*4,255)});
    stroke=good;
    stroke["color"]["g"]=stroke["color"]["b"]=255;
    rejected(fake.run(j,answer({stroke})),"表示");
}

void isolation(const Offline& fake) {
    auto j = job();
    j.references.push_back({1,1,{12,45,80,0}});
    rejected(fake.run(j,detail,"text-only","VLSIM"),"自動切替");
    auto other = j;
    other.request.effort="low";
    rejected(fake.run(other,detail,"normal","VLSIM"),"自動切替");
    rejected(fake.run(j,detail,"unsafe","VLSIMH"));
    for (const auto mode : {"mcp-enabled","more-servers"})
        rejected(fake.run(j,detail,mode,"VLSIMHQ"),"許可");
    for (const auto mode : {"mcp","tool","image","approval","reroute","duplicate","failed","effort"})
        rejected(fake.run(j,detail,mode,submitted));
    rejected(fake.run(j,detail,"no-final"));
    rejected(fake.run(j,detail,"late"));
}

void cancellation(const Offline& fake) {
    auto j = job();
    j.references.push_back({1,1,{125,63,15,255}});
    for (string_view mode : {"cancel","unconfirmed"}) {
        fake.setup(j,detail,mode);
        Reply reply;
        std::jthread worker([&](std::stop_token token) { reply=paint(j,token); });
        const auto until = std::chrono::steady_clock::now()+6s;
        while (!fake.trace().ends_with('B') && std::chrono::steady_clock::now()<until)
            std::this_thread::sleep_for(5ms);
        worker.request_stop();
        worker.join();
        CHECK(fake.trace()=="VLSIMHQTBX");
        rejected(reply,mode=="cancel" ? "中止" : "未確認");
        CHECK(std::distance(fs::directory_iterator(fake.dir),fs::directory_iterator{})==3);
    }
}
} // namespace

int run(const fs::path& self) {
    const auto dir = fs::temp_directory_path();
    {
        Offline fake(self);
        before_launch(fake);
        hand_drawn(fake);
        blank(fake);
        malformed(fake);
        isolation(fake);
        cancellation(fake);
    }
    CHECK(fs::is_empty(dir));
    return 0;
}
} // namespace paint_test

int main(int argc, char** argv) {
    if (argc!=3 || std::string_view(argv[1])!="--test") return paint_test::child(argc,argv);
    try { return paint_test::run(argv[2]); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; }
    catch (...) { std::cerr << "Unexpected fixture failure\n"; }
    return 1;
}
