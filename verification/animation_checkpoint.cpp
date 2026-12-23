// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/checkpoint.hpp"
#include "test_support.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string_view>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::animation;

static auto scan(const Timeline& timeline, CelId id) {
    const auto& doc=*timeline.document(id);
    const auto layer=doc.layer_pixels(doc.target().layer);
    std::vector<color::Rgba16> result;
    for (int y=0;y<doc.layers().height();++y)
        for (int x=0;x<doc.layers().width();++x) result.push_back(layer.pixel(x,y));
    return result;
}
static void draw(Timeline& timeline, TrackId track, Frame frame, color::Rgba16 color,int y) {
    auto t=timeline.target_at(track,frame).value();
    Brush pen{3,1,false,TipShape::Round};
    core::BrushPaint paint;
    paint.foreground=color;
    CHECK(timeline.ink(t,{Event::Begin,1,{9,y,16384,true}},pen,paint).verdict==Verdict::Ready);
    CHECK(timeline.ink(t,{Event::Move,1,{46,y,65535,true}},pen,paint).verdict==Verdict::Ready);
    CHECK(timeline.ink(t,{Event::End,1,{}},pen,paint).committed);
}
static std::unique_ptr<Timeline> fixture() {
    auto timeline=std::make_unique<Timeline>(50,96,64,10,Rate{24000,1001});
    auto& t=*timeline;
    CHECK(t.add_track(t.revision(),1,TrackRole::Character)==Verdict::Ready);
    CHECK(t.add_track(t.revision(),2,TrackRole::Background)==Verdict::Ready);
    CHECK(t.create_cel(t.revision(),10)==Verdict::Ready);
    CHECK(t.create_cel(t.revision(),11)==Verdict::Ready);
    CHECK(t.create_cel(t.revision(),12)==Verdict::Ready);
    CHECK(t.expose(t.revision(),1,{0,2},10)==Verdict::Ready);
    CHECK(t.expose(t.revision(),1,{3,8},11)==Verdict::Ready);
    CHECK(t.expose(t.revision(),2,{0,10},12)==Verdict::Ready);
    draw(t,1,0,{0,0,0,65535},12);
    draw(t,1,3,{50000,0,0,65535},28);
    draw(t,2,0,{0,0,45000,65535},40);
    CHECK(t.protect(t.revision(),10,true)==Verdict::Ready);
    CHECK(t.protect(t.revision(),12,true)==Verdict::Ready);
    CHECK(t.add_reference(t.revision(),{{0,10},ReferenceKind::Storyboard,"storyboard-01"})==Verdict::Ready);
    CHECK(t.add_reference(t.revision(),{{3,6},ReferenceKind::Draft3D,"draft-01"})==Verdict::Ready);
    return timeline;
}
static void verify(const Timeline& expected,Timeline& restored) {
    CHECK(restored.id()!=expected.id());
    CHECK(restored.revision()==expected.revision());
    CHECK(restored.frame_count()==10 && restored.rate().numerator==24000 && restored.rate().denominator==1001);
    CHECK(restored.role(1)==TrackRole::Character && restored.role(2)==TrackRole::Background);
    CHECK(!restored.target_at(1,2));
    CHECK(restored.target_at(1,0)->cel==10 && restored.target_at(1,1)->cel==10);
    CHECK(restored.target_at(1,3)->cel==11 && restored.target_at(1,7)->cel==11);
    CHECK(!restored.target_at(1,8));
    CHECK(restored.protected_cel(10) && !restored.protected_cel(11) && restored.protected_cel(12));
    CHECK(restored.references().size()==2 && restored.references()[1].asset=="draft-01");
    for (auto id:{10,11,12}) {
        CHECK(scan(expected,id)==scan(restored,id));
        CHECK(restored.document(id)->target().document!=expected.document(id)->target().document);
        CHECK(restored.document(id)->undo_depth()==0);
    }
    const auto old_target=expected.target_at(1,3).value();
    const auto new_target=restored.target_at(1,3).value();
    const auto protected_target=restored.target_at(1,0).value();
    CHECK(restored.ink(old_target,{Event::Begin,1,{1,1,65535,true}}).verdict==Verdict::Stale);
    CHECK(restored.ink(protected_target,{Event::Begin,1,{1,1,65535,true}}).verdict==Verdict::Invalid);
    CHECK(restored.create_layer(new_target)==Verdict::Ready);
    CHECK(scan(expected,10)==scan(restored,10));
}
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        std::random_device rnd;
        for (unsigned attempt=0;attempt<16;++attempt) {
            auto p=std::filesystem::temp_directory_path()/("slop-animation-test-"+std::to_string(rnd()));
            if (std::filesystem::create_directory(p)) { path=std::move(p); return; }
        }
        throw std::runtime_error("cannot stage animation test");
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path,ec); }
};
int main(int argc,char** argv) {
    auto original=fixture();
    if (argc==3 && std::string_view(argv[1])=="--write") {
        TimelineCheckpoint::save(*original,argv[2]); return 0;
    }
    if (argc==3 && std::string_view(argv[1])=="--read") {
        auto restored=TimelineCheckpoint::open(argv[2],60,100);
        verify(*original,*restored); return 0;
    }
    auto bytes=TimelineCheckpoint::encode(*original);
    CHECK(bytes==TimelineCheckpoint::encode(*original));
    auto restored=TimelineCheckpoint::decode(bytes,60,100);
    verify(*original,*restored);
    auto malformed=bytes;
    malformed[malformed.size()/2]^=1;
    CHECK(rejects([&]{ (void)TimelineCheckpoint::decode(malformed,60,100); }));
    CHECK(rejects([&]{ (void)TimelineCheckpoint::decode(bytes,50,100); }));
    CHECK(rejects([&]{ (void)TimelineCheckpoint::decode(bytes,60,9); }));
    CHECK(rejects([&]{ (void)TimelineCheckpoint::decode(
        std::span<const std::uint8_t>(bytes).first(bytes.size()-1),60,100); }));
    TempDir dir;
    auto path=dir.path/"project.slan";
    TimelineCheckpoint::save(*original,path);
    // In-progress save must fail before replacement, and Cancel must restore.
    auto target=original->target_at(1,3).value();
    CHECK(original->ink(target,{Event::Begin,1,{70,55,65535,true}}).verdict==Verdict::Ready);
    bool failed=false;
    try { TimelineCheckpoint::save(*original,path); } catch (const std::logic_error&) { failed=true; }
    CHECK(failed);
    CHECK(original->ink(target,{Event::Cancel,1,{}}).verdict==Verdict::Ready);
    auto on_disk=TimelineCheckpoint::open(path,61,200);
    verify(*original,*on_disk);
    TimelineCheckpoint::save(*original,path); // actual replacement
    auto replaced=TimelineCheckpoint::open(path,62,300);
    verify(*original,*replaced);
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path),std::filesystem::directory_iterator{})==1);
    std::cout<<"PASS: SLAN contains SLCR color/gray cels, exposures, locks and refs; fresh identity, corruption rejection and atomic replacement\n";
}
