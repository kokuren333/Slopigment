// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/generation/layerio/layers.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <utility>

void psd_checks();
#ifdef LAYERIO_TEST_STUDIO
void studio_checks();
#endif

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace gui;
using integration::Session;
using color::Rgba16;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
constexpr Rgba16 white{65535,65535,65535,65535};

void dot(Session& s, int x, int y, std::uint16_t pressure=65535, Brush brush={}) {
    CHECK(s.mapped_ink({Event::Begin,1,{x,y,pressure,true}},brush).verdict==Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,1,{}},{}).committed);
}
LayerId adopt(Session& s, int x, int y, RgbaImage image) {
    const auto& doc = s.document();
    const generation::Request req{doc.target(),{x,y,x+image.width,y+image.height},{},{},{},true};
    auto placement = generation::fit(req,std::move(image),doc.layers().width(),doc.layers().height());
    CHECK(generation::accept(s,placement).committed && generation::has_color(doc));
    CHECK(doc.undo_layer() && doc.target().layer==req.target.layer);
    return *doc.undo_layer();
}
void select(Session& s, LayerId id) {
    CHECK(s.select_layer(s.document().target(),id)==Verdict::Ready);
}

// Independent integer source-over with a separate rounded layer opacity.
Rgba16 scale(Rgba16 p, std::uint32_t amount) {
    const auto f = [=](std::uint32_t v) { return std::uint16_t((v*amount+32767)/65535); };
    return {f(p.r),f(p.g),f(p.b),f(p.a)};
}
Rgba16 over(Rgba16 p, Rgba16 d, unsigned opacity=65535) {
    p = scale(p,opacity);
    d = scale(d,65535-p.a);
    return {std::uint16_t(p.r+d.r),std::uint16_t(p.g+d.g),
            std::uint16_t(p.b+d.b),std::uint16_t(p.a+d.a)};
}

void png_samples() {
    // Read the stored transfer and chromaticity independently of the decoder.
    const auto be32 = [](const Bytes& bytes, std::size_t start) {
        std::uint32_t n{};
        for (int i=0; i<4; ++i) n=n*256+bytes.at(start+i);
        return n;
    };
    const RgbaImage raw{3,2,{17,25,192,0, 255,1,32,1, 19,50,218,255,
                             255,0,0,128, 255,255,255,0, 0,0,0,254}};
    auto file = encode_rgba_png(raw);
    CHECK(file[24]==8 && file[25]==6);
    CHECK(be32(file,33)==1 && be32(file,37)==0x73524742 && file.at(41)==0); // sRGB
    CHECK(encode_rgba_png(raw.rgba,3,2)==file);
    const auto read = read_rgba_png(file);
    CHECK(read.width==3 && read.height==2 && read.rgba==raw.rgba);
    CHECK(rejects([&]{ (void)read_png(file); }));
    for (std::size_t n=0; n<file.size(); ++n)
        CHECK(rejects([&]{ (void)read_rgba_png(std::span(file).first(n)); }));
    file[file.size()-20]^=1;
    CHECK(rejects([&]{ (void)read_rgba_png(file); }));
    CHECK(rejects([&]{ (void)encode_rgba_png(raw.rgba,2,2); }));
    CHECK(rejects([&]{ (void)encode_rgba_png(raw.rgba,-1,-1); }));
    CHECK(rejects([&]{ (void)encode_rgba_png({},32768,32768); }));
    CHECK(rejects([&]{ (void)encode_linear_rgba_png({2,1,{{0,0,0,0}}}); }));
    CHECK(rejects([&]{ (void)encode_linear_rgba_png({2,1,{{0,0,0,1},{1,2,3,2}}}); }));

    // A single sub-byte mark forces 16-bit straight linear storage. Verify
    // the unassociated wire samples as well as exact recovery of the working RGB.
    const LinearRgbaImage fine{4,1,{{1,0,1,1},{0,12345,0,24690},{},white}};
    const auto full = encode_linear_rgba_png(fine);
    CHECK(full[24]==16 && full[25]==6);
    CHECK(be32(full,33)==4 && be32(full,37)==0x67414d41 && be32(full,41)==100000); // gAMA
    CHECK(be32(full,49)==32 && be32(full,53)==0x6348524d); // cHRM
    const std::array<unsigned,8> xy{31270,32900,64000,33000,30000,60000,15000,6000};
    for (std::size_t i=0; i<xy.size(); ++i) CHECK(be32(full,57+i*4)==xy[i]);
    CHECK(read_linear_rgba_png(full).pixels==fine.pixels);
    auto untagged = full;
    untagged.erase(untagged.begin()+33,untagged.begin()+93);
    CHECK(rejects([&]{ (void)read_linear_rgba_png(untagged); }));
    const std::array<Byte,4> idat{'I','D','A','T'};
    const auto data = std::ranges::search(full,idat);
    CHECK(!data.empty());
    const auto start = std::size_t(data.end()-full.begin())+7;
    const Bytes samples{0, 255,255,0,0,255,255,0,1, 0,0,128,0,0,0,96,114};
    CHECK(std::ranges::equal(std::span(full).subspan(start,samples.size()),samples));
    CHECK(rejects([&]{ (void)read_png(full); }));
    CHECK(read_rgba_png(full).rgba==Bytes({0,0,0,0, 0,188,0,96, 0,0,0,0, 255,255,255,255}));
    const LinearRgbaImage exact{2,1,{{},{0,257,0,257}}};
    const auto compact = encode_linear_rgba_png(exact);
    CHECK(compact[24]==8 && compact[25]==6);
    CHECK(read_rgba_png(compact).rgba==Bytes({0,0,0,0,0,255,0,1}));
    CHECK(read_linear_rgba_png(compact).pixels==exact.pixels);
}

void generated_over_ink() {
    Session s(11,7,3);
    const auto& doc = s.document();
    dot(s,1,1);
    const auto ink = doc.target().layer;
    const auto alpha = doc.layers().canvas(ink).alpha(1,1);
    CHECK(alpha==65535);
    const auto top = adopt(s,1,1,{5,1,{255,0,0,128, 0,7,255,0, 0,0,255,64,
                                      0,255,0,255, 255,255,255,255}});
    const auto target = doc.target();
    const auto depth = doc.undo_depth();
    CHECK(depth==2 && generation::layer_pixel(doc,ink,1,1)==Rgba16{0,0,0,65535});
    const auto png = encode_png(doc);
    const auto transparent = read_linear_rgba_png(png);
    const auto visible = read_linear_rgba_png(encode_png(doc,PngBackground::WhitePaper));
    const auto rgba = read_rgba_png(png);
    CHECK(transparent.width==7 && transparent.height==3 && rgba.rgba.size()==7*3*4);
    CHECK(transparent.pixels[6]==Rgba16{} && visible.pixels[6]==white);
    CHECK(transparent.pixels[8]==Rgba16{32896,0,0,65535});
    CHECK(transparent.pixels[10]==Rgba16{0,0,16448,16448});
    CHECK(transparent.pixels[12]==white); // real white paint remains opaque
    CHECK(std::ranges::equal(std::span(rgba.rgba).subspan(8*4,4),Bytes{188,0,0,255}));
    CHECK(std::ranges::equal(std::span(rgba.rgba).subspan(10*4,4),Bytes{0,0,255,64}));
    const auto psd = psd::read_psd(encode_psd(doc));
    CHECK(psd.can_rewrite() && psd.has_merged_alpha() && psd.layers().size()==2);
    CHECK(psd.merged_image()==psd::MergedImage::StraightSrgb);
    CHECK(psd.layers()[0].file_id==ink && psd.layers()[1].file_id==top);
    CHECK(psd.layers()[1].pixels[8]==psd::Rgba8{255,0,0,128});
    CHECK(psd.layers()[1].pixels[9]==psd::Rgba8{}); // chroma canonicalizes alpha zero
    CHECK(psd.preview()[8]==psd::Rgba8{188,0,0,255});
    CHECK(psd.preview()[10]==psd::Rgba8{0,0,255,64} && psd.preview()[6]==psd::Rgba8{});
    for (int y=0; y<3; ++y) for (int x=0; x<7; ++x) {
        const auto i = std::size_t(7*y+x);
        const auto base = generation::layer_pixel(doc,ink,x,y);
        const auto src = generation::layer_pixel(doc,top,x,y);
        CHECK(transparent.pixels[i]==over(src,base));
        CHECK(visible.pixels[i]==generation::composite(doc,x,y));
        CHECK(visible.pixels[i]==over(src,over(base,white)));
        CHECK(psd.layers()[0].pixels[i]==psd::Rgba8{0,0,0,Byte((base.a+128)/257)});
        const auto c = color::to_srgb8(src);
        CHECK(psd.layers()[1].pixels[i]==psd::Rgba8{c.r,c.g,c.b,c.a});
        const auto& r=rgba.rgba;
        CHECK(psd.preview()[i]==psd::Rgba8{r[i*4],r[i*4+1],r[i*4+2],r[i*4+3]});
    }
    CHECK(doc.target()==target && doc.undo_depth()==depth && !doc.redo_depth());
    CHECK(s.undo().committed && !generation::has_color(doc));
    const auto mono = encode_png(doc);
    CHECK(mono[24]==16 && mono[25]==0 && read_png(mono).gray[8]==0);
    CHECK(s.redo().committed && *doc.undo_layer()!=top && encode_png(doc)==png);
    const auto next = psd::read_psd(encode_psd(doc));
    CHECK(next.layers()[1].file_id==doc.undo_layer() && !psd::compare_previews(psd,next).different);
}

void hidden_and_opacity() {
    const LayerModel::InitialLayer labels[]{{{41,true,65535},"線画"},{{9,false,45678},"下描き"}};
    core::RasterSnapshot raster(3,1,labels,41,66);
    Canvas::Tile line{};
    line[1]=32767;
    raster.insert_tile(9,0,0,line);
    Session s(12,std::move(raster));
    const auto& doc = s.document();
    const auto first = adopt(s,0,0,{2,1,{251,115,31,192, 0,0,255,255}});
    const auto second = adopt(s,1,0,{2,1,{255,0,0,255, 95,27,222,137}});
    CHECK(first==67 && second==68);
    select(s,first);
    CHECK(s.set_opacity(doc.target(),32768)==Verdict::Ready);
    select(s,second);
    CHECK(s.set_visible(doc.target(),false)==Verdict::Ready);
    const auto png = read_linear_rgba_png(encode_png(doc));
    const auto saved = psd::read_psd(encode_psd(doc));
    CHECK(saved.layers().size()==4 && saved.can_rewrite());
    CHECK(saved.layers()[0].name==u8"線画" && saved.layers()[0].file_id==41);
    CHECK(saved.layers()[1].name==u8"下描き" && saved.layers()[1].file_id==9);
    CHECK(!saved.layers()[1].visible && saved.layers()[1].pixels[1].a==127);
    CHECK(saved.layers()[2].name==u8"Layer 67" && saved.layers()[2].opacity==128);
    CHECK(saved.layers()[2].pixels[1]==psd::Rgba8{0,0,255,255});
    CHECK(saved.layers()[3].file_id==second && !saved.layers()[3].visible);
    CHECK(saved.layers()[3].pixels[2]==psd::Rgba8{95,27,222,137});
    CHECK(saved.preview()[1]==psd::Rgba8{0,0,255,128} && saved.preview()[2]==psd::Rgba8{});
    const auto expected = layerio::capture(doc,layerio::Output::Psd).expand();
    CHECK(expected.matches(saved));
    auto wrong = saved.layers()[3].pixels;
    wrong[2].b ^= 1;
    const auto damaged = psd::read_psd(psd::replace_layer_pixels(saved,second,wrong));
    CHECK(damaged.can_rewrite() && psd::compare_previews(saved,damaged)==psd::Difference{3});
    CHECK(!expected.matches(damaged));
    CHECK(rejects([&]{ (void)layerio::capture(doc,layerio::Output::Png).expand(); }));
    for (int x=0; x<3; ++x)
        CHECK(png.pixels[x]==scale(generation::layer_pixel(doc,first,x,0),32768));
    CHECK(png.pixels[1]==Rgba16{0,0,32768,32768});
    select(s,first);
    CHECK(s.set_opacity(doc.target(),0)==Verdict::Ready);
    CHECK(read_linear_rgba_png(encode_png(doc)).pixels==std::vector<Rgba16>(3));
    const auto muted = psd::read_psd(encode_psd(doc));
    CHECK(muted.layers()[2].opacity==0 && muted.layers()[2].pixels==saved.layers()[2].pixels);
    CHECK(std::ranges::all_of(muted.preview(),[](auto p){return p==psd::Rgba8{};}));
}

void detached_and_mono() {
    Session s(13,65,65);
    const auto& doc = s.document();
    dot(s,1,2,24761);
    const auto gray = read_png(encode_png(doc));
    for (int y=0; y<65; ++y) for (int x=0; x<65; ++x)
        CHECK(gray.gray[y*65+x]==doc.layers().sample_gray(x,y));
    const auto ink = read_linear_rgba_png(encode_png(doc,PngBackground::Transparent));
    CHECK(ink.pixels[2*65+1]==Rgba16{0,0,0,24761});
    CHECK(psd::read_psd(encode_psd(doc)).merged_image()==psd::MergedImage::WhiteMatte);
    const auto id = adopt(s,63,63,{2,2,{1,33,178,255, 255,0,0,120, 0,0,0,0, 90,13,52,255}});
    auto frozen = layerio::capture(doc,layerio::Output::Psd);
    auto composite = layerio::capture(doc,layerio::Output::Png);
    const auto before = encode_psd(doc);
    select(s,id);
    generation::set_paint(s,{{0,65535,0,65535}});
    dot(s,64,64);
    CHECK(generation::layer_pixel(doc,id,64,64)==Rgba16{0,65535,0,65535});
    const auto frame = std::move(frozen).expand();
    const auto saved = psd::read_psd(before);
    CHECK(frame.encode()==before && frame.matches(saved));
    CHECK(!frame.matches(psd::read_psd(encode_psd(doc))));
    CHECK(saved.layers().back().pixels.back()==psd::Rgba8{90,13,52,255});
    const auto old = std::move(composite).flatten();
    CHECK(old.pixels.back()==color::from_srgb8({90,13,52,255}));
    CHECK(old.pixels[63*65+63]==color::from_srgb8({1,33,178,255}));
    CHECK(old.pixels[63*65+64]==color::from_srgb8({255,0,0,120}));
    CHECK(old.pixels[64*65+63]==Rgba16{});
    CHECK(s.undo().committed && encode_psd(doc)==before);
}

void guardrails() {
    Session s(14,2,1);
    const auto& doc = s.document();
    const auto top = adopt(s,0,0,{1,1,{200,20,35,177}});
    CHECK(s.mapped_ink({Event::Begin,7,{1,0,65535,true}},{}).verdict==Verdict::Ready);
    CHECK(rejects([&]{ (void)encode_psd(doc); }) && rejects([&]{ (void)encode_png(doc); }));
    CHECK(doc.drawing() && s.mapped_ink({Event::Cancel,7,{}},{}).verdict==Verdict::Ready);
    select(s,top);
    CHECK(s.set_locked(doc.target(),true)==Verdict::Ready);
    CHECK(rejects([&]{ (void)encode_psd(doc); }));
    CHECK(read_rgba_png(encode_png(doc)).rgba[3]==177);
    CHECK(s.set_locked(doc.target(),false)==Verdict::Ready);
    CHECK(s.set_opacity(doc.target(),1)==Verdict::Ready);
    CHECK(rejects([&]{ (void)encode_psd(doc); }));
    CHECK(read_linear_rgba_png(encode_png(doc)).pixels[0].a==1);

    Session faint(15,1,1);
    dot(faint,0,0,1);
    CHECK(rejects([&]{ (void)encode_psd(faint.document()); }));
    CHECK(read_png(encode_png(faint.document())).gray[0]==65534);
    adopt(faint,0,0,{1,1,{255,0,0,128}});
    CHECK(rejects([&]{ (void)encode_psd(faint.document()); }));
    CHECK(faint.document().undo_depth()==2);
    Session huge(16,32768,32768);
    CHECK(rejects([&]{ (void)encode_psd(huge.document()); }));
    try { (void)encode_png(huge.document()); CHECK(false); } catch (const std::length_error&) {}
    const LayerModel::InitialLayer one[]{{{1},"A"}};
    Session wide(17,core::RasterSnapshot(1,1,one,1,0xffff'ffffu));
    CHECK(adopt(wide,0,0,{1,1,{255,1,1,255}})==0x1'0000'0000ull);
    CHECK(rejects([&]{ (void)encode_psd(wide.document()); }));
    CHECK(read_rgba_png(encode_png(wide.document())).rgba==Bytes{255,1,1,255});
    Session dpi(18,core::RasterSnapshot(1,1,one,1,1,300));
    adopt(dpi,0,0,{1,1,{2,3,4,255}});
    CHECK(rejects([&]{ (void)encode_psd(dpi.document()); }));
    const std::string name(256,'L');
    const LayerModel::InitialLayer too_long[]{{{1},name}};
    Session named(19,core::RasterSnapshot(1,1,too_long,1,1));
    adopt(named,0,0,{1,1,{2,3,4,255}});
    CHECK(rejects([&]{ (void)encode_psd(named.document()); }));

    // The document overload must not inherit the lock omission of the
    // original, explicitly mono-only snapshot writer.
    Session locked(22,1,1);
    CHECK(locked.set_locked(locked.document().target(),true)==Verdict::Ready);
    CHECK(rejects([&]{ (void)encode_psd(locked.document()); }));
    CHECK(locked.set_locked(locked.document().target(),false)==Verdict::Ready);
    CHECK(locked.set_opacity(locked.document().target(),128)==Verdict::Ready);
    CHECK(rejects([&]{ (void)encode_psd(locked.document()); }));
    CHECK(locked.set_opacity(locked.document().target(),129)==Verdict::Ready);
    CHECK(psd::read_psd(encode_psd(locked.document())).layers()[0].opacity==1);
}

void alpha_precision() {
    // Exercise every 16-bit alpha without ever constructing a large image.
    // The three channels include an endpoint, its neighbour and an interior value.
    for (unsigned high=0; high<256; ++high) {
        LinearRgbaImage src{16,16,{}};
        for (unsigned low=0; low<256; ++low) {
            const auto a=std::uint16_t(high*256+low);
            src.pixels.push_back({a,std::uint16_t(a ? a-1 : 0),std::uint16_t(a/3),a});
        }
        const auto file=encode_linear_rgba_png(src);
        CHECK(file[24]==16 && file[25]==6);
        CHECK(read_linear_rgba_png(file).pixels==src.pixels);
    }
}

void normal_overlap() {
    // Exercise all byte alpha / byte opacity pairs on alternating transparent
    // and solid blue pixels. Only opacity is changed between exports.
    Session s(21,16,16);
    const auto& doc=s.document();
    RgbaImage ground{16,16,{}}, wash{16,16,{}};
    for (int i=0; i<256; ++i) {
        ground.rgba.insert(ground.rgba.end(),{0,0,255,Byte(i%2 ? 0 : 255)});
        wash.rgba.insert(wash.rgba.end(),{255,0,0,Byte(i)});
    }
    const auto base=adopt(s,0,0,std::move(ground));
    const auto red=adopt(s,0,0,std::move(wash));
    select(s,red);
    for (int opacity=0; opacity<256; ++opacity) {
        CHECK(s.set_opacity(doc.target(),257*opacity)==Verdict::Ready);
        const auto png=encode_png(doc);
        const auto exact=read_linear_rgba_png(png);
        const auto bytes=read_rgba_png(png);
        const auto psd=psd::read_psd(encode_psd(doc));
        CHECK(psd.can_rewrite() && psd.layers().size()==3 && psd.layers()[1].file_id==base);
        CHECK(psd.layers()[2].opacity==opacity && psd.layers()[2].file_id==red);
        for (int i=0; i<256; ++i) {
            const auto a=std::uint16_t(i*257);
            const Rgba16 bg = i%2 ? Rgba16{} : Rgba16{0,0,65535,65535};
            const auto expected=over({a,0,0,a},bg,opacity*257);
            CHECK(exact.pixels[i]==expected);
            CHECK(generation::composite(doc,i%16,i/16)==over({a,0,0,a},over(bg,white),opacity*257));
            const auto p=psd.preview()[i];
            CHECK(p.a==(i%2 ? (i*opacity+127)/255 : 255));
            CHECK(psd.layers()[2].pixels[i]==psd::Rgba8{Byte(i ? 255 : 0),0,0,Byte(i)});
            CHECK(p==psd::Rgba8{bytes.rgba[i*4],bytes.rgba[i*4+1],bytes.rgba[i*4+2],bytes.rgba[i*4+3]});
            if (i%2 && p.a) CHECK(p.r==255 && !p.g && !p.b);
        }
        if (opacity==255) CHECK(psd.preview()[128]==psd::Rgba8{188,0,187,255});
    }
}

void ink_promotion() {
    Session s(20,67,2);
    const auto& doc=s.document();
    dot(s,1,1);
    dot(s,65,1,30001);
    const auto ink_only=encode_png(doc);
    generation::set_paint(s,{{65535,0,0,65535}});
    dot(s,1,1);
    CHECK(doc.layer_pixels(1).is_color() && doc.layer_pixels(1).color_tile_count()==1);
    CHECK(rejects([&]{ (void)bridge::capture(doc); }));
    const auto before=encode_psd(doc);
    const auto layer=psd::read_psd(before);
    CHECK(layer.layers().size()==1 && layer.layers()[0].pixels[68]==psd::Rgba8{255,0,0,255});
    CHECK(layer.layers()[0].pixels[132]==psd::Rgba8{0,0,0,117});
    const auto raw=read_linear_rgba_png(encode_png(doc));
    CHECK(raw.pixels[68]==Rgba16{65535,0,0,65535} && raw.pixels[132]==Rgba16{0,0,0,30001});
    // An erased color override must not reveal the original black ink.
    dot(s,1,1,65535,{4,0,true});
    CHECK(generation::layer_pixel(doc,1,1,1)==Rgba16{});
    const auto erased=psd::read_psd(encode_psd(doc));
    CHECK(erased.layers()[0].pixels[68]==psd::Rgba8{});
    CHECK(erased.layers()[0].pixels[132]==layer.layers()[0].pixels[132]);
    CHECK(read_linear_rgba_png(encode_png(doc)).pixels[68]==Rgba16{});
    CHECK(s.undo().committed && encode_psd(doc)==before);
    CHECK(s.undo().committed && !generation::has_color(doc) && encode_png(doc)==ink_only);
}
} // namespace

int main() try {
    png_samples();
    generated_over_ink();
    hidden_and_opacity();
    detached_and_mono();
    guardrails();
    alpha_precision();
    normal_overlap();
    ink_promotion();
    psd_checks();
#ifdef LAYERIO_TEST_STUDIO
    studio_checks();
#endif
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"%s\n",error.what());
    return 1;
}
