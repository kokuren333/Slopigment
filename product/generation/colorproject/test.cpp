// SPDX-License-Identifier: Apache-2.0
#include "product/generation/colorproject/commands.hpp"
#include "product/generation/api.hpp"
#include "product/slpj/fixture.hpp"
#include "modules/project/wire.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <utility>

namespace slopigment::studio::colorproject::test {
using slpj::Buffer;
using slpj::Bytes;
using slpj::test::saved;
using slpj::test::stroke;
using generation::layer_pixel;
using generation::composite;
using color::Rgba16;
constexpr auto high = LayerId{1} << 42;

#ifdef COLORPROJECT_TEST_STUDIO
void gui_roundtrip();
#endif
void review_after_open();

void compare(const core::Document& a, const core::Document& b) {
    const auto& lhs = a.layers();
    const auto& rhs = b.layers();
    CHECK(a.dpi() == b.dpi() && lhs.width() == rhs.width() && lhs.height() == rhs.height());
    CHECK(lhs.selected_id() == rhs.selected_id() && lhs.last_layer_id() == rhs.last_layer_id());
    CHECK(lhs.layer_count() == rhs.layer_count() && lhs.has_color() == rhs.has_color());
    for (std::size_t i = 0; i < lhs.layer_count(); ++i) {
        const auto x = lhs.layer_at(i), y = rhs.layer_at(i);
        CHECK(x.id == y.id && x.visible == y.visible && x.opacity == y.opacity);
        CHECK(a.locked(x.id) == b.locked(x.id));
        if (i) {
            CHECK(lhs.name(x.id) == rhs.name(x.id));
            CHECK(a.layer_pixels(x.id).is_color() == b.layer_pixels(x.id).is_color());
            CHECK(a.layer_pixels(x.id).color_tile_count() == b.layer_pixels(x.id).color_tile_count());
        }
        for (int v=0; v<lhs.height(); ++v) for (int u=0; u<lhs.width(); ++u) {
            CHECK(layer_pixel(a,x.id,u,v) == layer_pixel(b,y.id,u,v));
            if (!i) CHECK(composite(a,u,v) == composite(b,u,v));
        }
    }
}

void compatibility() {
    const auto fixture = slpj::test::unhex(SLPJ_V3);
    constexpr auto id = 0x2011223344556677ULL;
    constexpr auto hidden = 0x0102030405060708ULL;
    slpj::Opened opened;
    CHECK(fixture.size()==173);
    CHECK(slpj::open(fixture,41,opened,{fixture.size(),40959})==Error::LimitExceeded);
    CHECK(slpj::open(fixture,41,opened,{fixture.size(),40960})==Error::None);
    const auto& doc = opened.session->document();
    CHECK(opened.project_id==id && doc.dpi()==600 && doc.target()==Target{41,0,7});
    CHECK(doc.layers().last_layer_id()==0x1000000000000000ULL && doc.layers().layer_count()==4);
    CHECK(doc.layers().layer_at(1).id==hidden && !doc.layers().layer_at(1).visible);
    CHECK(doc.layers().layer_at(2).id==7 && doc.layers().layer_at(3).id==573);
    CHECK(doc.locked(hidden) && !doc.locked(7) && doc.locked(573));
    CHECK(doc.layers().name(hidden)=="墨" && doc.layers().name(7)=="彩" && doc.layers().name(573)=="彩");
    CHECK(!doc.layer_pixels(hidden).is_color() && doc.layer_pixels(573).is_color());
    CHECK(!doc.layer_pixels(573).color_tile_count() && doc.layers().layer_at(3).opacity==32769);
    CHECK(doc.layers().canvas(hidden).alpha(64,0)==1 && doc.layers().canvas(hidden).alpha(64,1)==61441);
    CHECK(layer_pixel(doc,7,64,0)==Rgba16{1,2,3,7} && layer_pixel(doc,7,64,1)==Rgba16{32769,0,65535,65535});
    CHECK(composite(doc,64,0)==Rgba16{65529,65530,65531,65535});
    CHECK(saved(doc,id)==fixture);
    std::optional<core::RasterSnapshot> copy;
    CHECK(slpj::freeze(doc,copy)==Error::None && saved(*copy,id)==fixture);

    // Reversible straight RGBA8, including a hidden layer and a black layer.
    project::Project legacy{3,1,120,4,8,77,{
        {4,false,50963,"色",{255,0,0,1, 0,0,0,0, 31,73,157,207}},
        {6,true,65535,"線",{0,0,0,1, 0,0,0,128, 0,0,0,255}}
    }};
    Buffer v1;
    CHECK(project::encode(legacy,v1)==Error::None);
    CHECK(slpj::open(v1,42,opened,{v1.size(),40959})==Error::LimitExceeded);
    CHECK(saved(doc,id)==fixture);
    CHECK(slpj::open(v1,42,opened,{v1.size(),40960})==Error::None);
    const auto& migrated = opened.session->document();
    CHECK(migrated.layer_pixels(4).is_color() && !migrated.layer_pixels(6).is_color());
    for (const auto& layer : legacy.layers) {
        for (int x=0; x<3; ++x) {
            const auto* p = layer.rgba.data()+4*x;
            CHECK(color::to_srgb8(layer_pixel(migrated,layer.id,x,0))==color::Srgba8{p[0],p[1],p[2],p[3]});
        }
    }
    const auto v3=saved(migrated,77);
    CHECK(v3[4]==3 && migrated.dpi()==120 && migrated.layers().last_layer_id()==8);
    slpj::Opened verified;
    CHECK(slpj::open(v3,43,verified)==Error::None);
    compare(migrated,verified.session->document());
    for (const auto alpha : {0,1}) {
        legacy.layers[0].rgba[0]=1;
        legacy.layers[0].rgba[3]=static_cast<std::uint8_t>(alpha);
        CHECK(project::encode(legacy,v1)==Error::None);
        CHECK(slpj::open(v1,44,opened)==Error::Unsupported);
        CHECK(saved(opened.session->document(),77)==v3);
        project::Project raw;
        CHECK(project::decode(v1,raw)==Error::None && raw==legacy);
    }
}

void roundtrip() {
    const LayerModel::InitialLayer ink[]{{{high+3,false,123}, "線"}, {{7,true,35129}, "線"}};
    core::RasterSnapshot raster(131,67,ink,7,high+9,600);
    raster.lock_layer(high+3);
    raster.insert_tile(high+3,2,1,{1,12345,65535});
    integration::Session s(1,std::move(raster));
    const auto& doc = s.document();
    stroke(s,63,63,43210);
    const auto manual = saved(doc);
    CHECK(manual[4] == 2);
    const generation::Request req{doc.target(),{63,63,66,65},{},{},{},true};
    const auto placement = generation::fit(req,{3,2,{
        255,7,23,128, 0,255,0,0, 0,0,255,33, 1,2,3,1, 64,128,255,255, 7,50,130,245}},131,67);
    CHECK(generation::accept(s,placement).committed);
    CHECK(doc.undo_depth()==2 && doc.undo_layer()==high+10 && doc.target().layer==7);
    CHECK(layer_pixel(doc,7,63,63).a==43210 && layer_pixel(doc,high+10,64,63)==Rgba16{});
    CHECK(s.select_layer(doc.target(),high+10)==Verdict::Ready);
    const auto before = saved(doc);
    CHECK(before[4]==3 && before[6]==3 && doc.layer_pixels(high+10).color_tile_count()==4);
    generation::set_paint(s,{{301,4567,8821,10997}});
    stroke(s,130,66,65535);
    CHECK(layer_pixel(doc,high+10,130,66)==Rgba16{301,4567,8821,10997});
    const auto edited = saved(doc);
    CHECK(s.undo().committed && saved(doc)==before && s.redo().committed && saved(doc)==edited);
    CHECK(s.set_opacity(doc.target(),53731)==Verdict::Ready);
    const Save save{doc.target(),2};
    Buffer bytes;
    CHECK(save.encode(doc,bytes)==Error::None);
    std::optional<core::RasterSnapshot> copy;
    CHECK(save.freeze(doc,copy)==Error::None && copy && copy->source()==doc.target());
    slpj::Opened result;
    const Open command{doc.target()};
    CHECK(command.prepare(bytes,result)==Error::None);
    CHECK(command.check(&doc,false)==Error::Denied && command.check(&doc,true)==Error::None);
    CHECK(result.project_id==2 && result.session->document().target()==Target{3,0,high+10});
    const auto& reopened = result.session->document();
    CHECK(!reopened.undo_depth() && !reopened.redo_depth() && !reopened.drawing());
    compare(doc,reopened);
    CHECK(saved(reopened,2)==bytes);
    // Mutate the same tile after capture, then encode only the frozen copy.
    stroke(s,130,66,65535);
    CHECK(layer_pixel(doc,high+10,130,66)!=layer_pixel(reopened,high+10,130,66));
    Buffer prior;
    CHECK(save.encode(*copy,prior)==Error::None && prior==bytes && saved(doc,2)!=bytes);
    CHECK(s.undo().committed && saved(doc,2)==bytes);
    CHECK(s.set_visible(doc.target(),false)==Verdict::Ready);
    CHECK(s.set_locked(doc.target(),true)==Verdict::Ready);
    CHECK(save.encode(doc,bytes)==Error::Stale && command.check(&doc,true)==Error::Stale);
    Buffer frozen;
    CHECK(save.encode(*copy,frozen)==Error::None && frozen==bytes && saved(doc,2)!=bytes);
    stroke(*result.session,5,5,33333);
    CHECK(result.session->undo().committed && saved(reopened,2)==bytes);
    CHECK(result.session->redo().committed && saved(reopened,2)!=bytes);
    const auto live = saved(reopened,2);
    const auto* owner = result.session.get();
    CHECK(Open{reopened.target()}.prepare(bytes,result)==Error::InvalidRequest);
    CHECK(result.session.get()==owner && saved(reopened,2)==live && reopened.undo_depth()==1);
    CHECK(slpj::open_next(saved(doc,2),3,result)==Error::None);
    compare(doc,result.session->document());
    CHECK(result.session->create_layer(result.session->document().target())==Verdict::Ready);
    CHECK(result.session->document().target().layer==high+11);
}

void sparse_corners() {
    // The largest canvas can only pass if the codec visits sparse storage.
    for (auto [w,h] : {std::pair{257,129}, {1920,1080}, {4096,4096}, {32768,32768}}) {
        integration::Session session(19,w,h);
        const auto& doc = session.document();
        const std::pair<int,int> corners[]{{0,0},{w-1,0},{0,h-1},{w-1,h-1}};
        std::uint16_t alpha=41;
        for (auto [x,y] : corners) stroke(session,x,y,alpha++);
        CHECK(generation::accept(session,{doc.target(),w-1,h-1,{1,1,{255,11,121,67}}}).committed);
        CHECK(session.select_layer(doc.target(),2)==Verdict::Ready);
        generation::set_paint(session,{{33,257,1983,49347}});
        for (auto [x,y] : corners) stroke(session,x,y,62341);
        CHECK(session.set_opacity(doc.target(),18221)==Verdict::Ready);
        constexpr slpj::Limits small{1024*1024,1024*1024};
        const auto bytes = saved(doc,71,small);
        CHECK(bytes[4]==3 && bytes.size()<small.file_bytes);
        slpj::Opened open;
        CHECK(slpj::open(bytes,20,open,small)==Error::None);
        const auto& result = open.session->document();
        CHECK(result.layers().width()==w && result.layers().height()==h);
        CHECK(result.layers().layer_count()==3 && result.layers().selected_id()==2);
        CHECK(result.layers().layer_at(1).id==1 && result.layers().layer_at(2).id==2);
        CHECK(result.layers().layer_at(2).opacity==18221);
        for (auto [x,y] : corners) {
            CHECK(layer_pixel(result,1,x,y).a && layer_pixel(result,2,x,y).g);
            CHECK(layer_pixel(doc,1,x,y)==layer_pixel(result,1,x,y));
            CHECK(layer_pixel(doc,2,x,y)==layer_pixel(result,2,x,y));
            CHECK(composite(doc,x,y)==composite(result,x,y));
        }
        CHECK(layer_pixel(result,2,w/2,h/2)==Rgba16{});
        CHECK(saved(result,71,small)==bytes);
    }
}

void promotion() {
    integration::Session s(9,193,1);
    const auto& doc = s.document();
    stroke(s,4,0,44444);
    stroke(s,130,0,22222);
    generation::set_paint(s,{{7,2,1,13}});
    stroke(s,4,0,65535);
    CHECK(doc.layer_pixels(1).is_color() && doc.layer_pixels(1).color_tile_count()==1);
    const slpj::Limits exact{1024,5*Canvas::tile_bytes()};
    const auto mixed = saved(doc,71,exact);
    CHECK(mixed.size()==56+20+2*12+64*(2+8)+4);
    slpj::Opened opened;
    CHECK(slpj::open(mixed,10,opened,exact)==Error::None);
    compare(doc,opened.session->document());
    CHECK(!s.mapped_ink({Event::Begin,1,{4,0,65535,true}},{1,0,true}).committed);
    CHECK(s.mapped_ink({Event::End,1,{}},{}).committed);
    CHECK(layer_pixel(doc,1,4,0)==Rgba16{} && layer_pixel(doc,1,130,0).a==22222);
    const auto erased = saved(doc);
    CHECK(slpj::open(erased,11,opened)==Error::None);
    compare(doc,opened.session->document());
    CHECK(saved(opened.session->document())==erased);
}

void repair(Buffer& bytes, std::size_t start, std::size_t end) {
    // Deliberately independent of the product checksum implementation.
    std::uint32_t crc = 0xffffffffu;
    for (auto b : Bytes{bytes}.subspan(start,end-start)) {
        crc ^= b;
        for (int i=0; i<8; ++i) crc = (crc>>1) ^ (crc&1 ? 0xedb88320u : 0);
    }
    for (unsigned i=0; i<4; ++i) bytes.at(end+i)=static_cast<std::uint8_t>(~crc>>(8*i));
}

void invalid() {
    integration::Session s(8,65,65);
    CHECK(generation::accept(s,{s.document().target(),64,64,{1,1,{31,37,99,1}}}).committed);
    const auto good = saved(s.document());
    CHECK(good.size()==120);
    slpj::Opened live{77,std::make_unique<integration::Session>(10,10,10)};
    stroke(*live.session,1,1,17);
    stroke(*live.session,8,8,1999);
    CHECK(live.session->undo().committed);
    const auto previous = saved(live.session->document());
    const auto* owner = live.session.get();
    const auto reject = [&](Bytes data, slpj::Limits limits = {}) {
        CHECK(slpj::open(data,11,live,limits)!=Error::None);
        CHECK(live.session.get()==owner && live.project_id==77 && saved(owner->document())==previous);
        CHECK(owner->document().undo_depth()==1 && owner->document().redo_depth()==1);
    };
    for (std::size_t n=0; n<good.size(); ++n) reject(Bytes{good}.first(n));
    for (std::size_t i=0; i<good.size(); ++i) for (unsigned bit=0; bit<8; ++bit) {
        auto bad = good;
        bad[i]^=static_cast<std::uint8_t>(1u<<bit);
        reject(bad);
    }
    auto bad = good;
    bad.push_back(0);
    reject(bad);
    for (auto i : {4,6,7,20,24,32,40,48,50,52,76,84,88,92,96,98,100,104,106,108,112}) {
        bad = good;
        bad[i] = i==76 ? 1 : i==32 || i==24 || i==40 ? 0 : 255;
        if (i>=96 && i<112) {
            if (i>=104) bad[i+1]=255; // a component > alpha, even with valid CRCs
            repair(bad,96,112);
        }
        repair(bad,0,116);
        reject(bad);
    }
    reject(good,{good.size()-1});
    reject(good,{good.size(),sizeof(core::LayerPixels::Tile)-1});
    reject(good,{good.size(),sizeof(core::LayerPixels::Tile),64});
    reject(good,{good.size(),sizeof(core::LayerPixels::Tile),65,65*65-1});
    reject(good,{good.size(),sizeof(core::LayerPixels::Tile),65,65*65,1});
    reject(good,{good.size(),sizeof(core::LayerPixels::Tile),65,65*65,2,2*128*128-1});
    const auto& doc=s.document();
    Buffer out{12,34};
    CHECK(slpj::encode(doc,71,out,{good.size(),32767})==Error::LimitExceeded && out==Buffer{12,34});
    std::optional<core::RasterSnapshot> copy;
    CHECK(slpj::freeze(doc,copy)==Error::None && saved(*copy)==good);
    CHECK(s.mapped_ink({Event::Begin,1,{3,3,65535,true}},{}).verdict==Verdict::Ready);
    CHECK(slpj::freeze(doc,copy)==Error::Busy && saved(*copy)==good);
    CHECK(slpj::encode(doc,71,out)==Error::Busy && out==Buffer{12,34});
    CHECK(s.capture_lost());
    CHECK(slpj::open(good,11,live,{good.size(),32768})==Error::None);
    compare(doc,live.session->document());
}
} // namespace slopigment::studio::colorproject::test

int main() try {
    using namespace slopigment::studio::colorproject::test;
    compatibility();
    roundtrip();
    promotion();
    sparse_corners();
    invalid();
    review_after_open();
#ifdef COLORPROJECT_TEST_STUDIO
    gui_roundtrip();
#endif
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
