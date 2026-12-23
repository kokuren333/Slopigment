// SPDX-License-Identifier: Apache-2.0
#include "modules/core/psd.hpp"
#include "modules/core/checkpoint.hpp"
#include "test_support.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::core;
namespace fs=std::filesystem;
constexpr int w=12,h=8;

static std::vector<std::uint8_t> read(const fs::path& path) {
    std::ifstream f(path,std::ios::binary);
    CHECK(f.good());
    return {std::istreambuf_iterator<char>(f),{}};
}
struct Reader {
    const std::vector<std::uint8_t>& b;
    std::size_t p{};
    std::uint32_t get(unsigned n) {
        CHECK(n<=4 && p+n<=b.size());
        std::uint32_t v{};
        while(n--)v=(v<<8)|b[p++];
        return v;
    }
    std::string str(std::size_t n) {
        CHECK(p+n<=b.size());
        std::string s(reinterpret_cast<const char*>(b.data()+p),n);p+=n;return s;
    }
    void skip(std::size_t n){CHECK(n<=b.size()-p);p+=n;}
};
struct Info{
    int x,y,ww,hh;
    int opacity,flags;
    std::vector<std::uint16_t> name;
    std::array<std::uint32_t,4> len{};
};
static void parse_check(const Document& doc,const std::vector<std::uint8_t>& bytes) {
    Reader r{bytes};
    CHECK(r.str(4)=="8BPS" && r.get(2)==1);
    CHECK(r.get(4)==0 && r.get(2)==0);
    CHECK(r.get(2)==3 && r.get(4)==h && r.get(4)==w && r.get(2)==8 && r.get(2)==3);
    CHECK(r.get(4)==0);
    const auto resource_size=r.get(4);
    CHECK(resource_size==28 && r.str(4)=="8BIM" && r.get(2)==1005);
    CHECK(r.get(2)==0 && r.get(4)==16);
    for(int i=0;i<2;++i)CHECK(r.get(4)==600u*65536 && r.get(2)==1 && r.get(2)==1);
    const auto section_length=r.get(4); const auto section_end=r.p+section_length;
    const auto info_length=r.get(4);const auto info_end=r.p+info_length;
    CHECK(info_length%2==0);
    CHECK(r.get(2)==5);
    std::vector<Info> layers;
    for(int i=0;i<5;++i) {
        Info l{};
        l.y=int(r.get(4));l.x=int(r.get(4));l.hh=int(r.get(4))-l.y;l.ww=int(r.get(4))-l.x;
        CHECK(l.x>=0 && l.y>=0 && l.x+l.ww<=w && l.y+l.hh<=h && l.ww>0 && l.hh>0);
        CHECK(r.get(2)==4);
        constexpr std::array<std::uint32_t,4> ids{0,1,2,65535};
        for(int c=0;c<4;++c){CHECK(r.get(2)==ids[c]);l.len[c]=r.get(4);CHECK(l.len[c]==2u+unsigned(l.ww*l.hh));}
        CHECK(r.str(4)=="8BIM" && r.str(4)=="norm");
        l.opacity=int(r.get(1));CHECK(r.get(1)==0); l.flags=int(r.get(1));CHECK(r.get(1)==0);
        auto extra_size=r.get(4);auto end=r.p+extra_size;
        CHECK(r.get(4)==0 && r.get(4)==0);
        auto pascal=r.get(1);r.skip(pascal);r.skip((4-(pascal+1)%4)%4);
        CHECK(r.str(4)=="8BIM" && r.str(4)=="luni");
        const auto unicode_len=r.get(4);const auto count=r.get(4);
        CHECK(unicode_len==4+2*count+2);
        for(unsigned j=0;j<count;++j)l.name.push_back(static_cast<std::uint16_t>(r.get(2)));
        CHECK(r.get(2)==0);
        const bool locked=i==1||i==4;
        if(locked){CHECK(r.str(4)=="8BIM" && r.str(4)=="lspf" && r.get(4)==4 && r.get(4)==7);}
        CHECK(r.p==end);
        layers.push_back(l);
    }
    CHECK(layers[0].name==std::vector<std::uint16_t>{0x7a7a}); // 空
    CHECK(layers[1].name==std::vector<std::uint16_t>({0x975e,0x8868,0x793a})); // 非表示
    CHECK(layers[2].name==std::vector<std::uint16_t>({0x5f69,0x8272})); // 彩色
    CHECK(layers[3].name==std::vector<std::uint16_t>({0x7dda,0x753b,0xd83d,0xdd8a})); // 線画🖊
    CHECK(layers[4].name==std::vector<std::uint16_t>({'P','a','p','e','r'}));
    CHECK(layers[0].ww==1 && layers[0].hh==1);
    CHECK(layers[1].flags&2);
    CHECK(layers[2].opacity==128 && layers[3].opacity==255 && layers[1].opacity==156);
    // At (x,y) every layer is still the native independent channel before
    // visibility/opacity, even when it is hidden. Also prove no ink outside
    // the cropped record was lost.
    for(unsigned i=0;i<5;++i) {
        const auto& l=layers[i];
        std::vector<std::array<int,4>> decoded(std::size_t(w*h));
        for(int c=0;c<4;++c) {
            CHECK(r.get(2)==0);
            for(int y=l.y;y<l.y+l.hh;++y)
                for(int x=l.x;x<l.x+l.ww;++x)
                    decoded[std::size_t(y*w+x)][c]=int(r.get(1));
        }
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
            color::Srgba8 px{255,255,255,255};
            if(i!=4)px=color::to_srgb8(doc.layer_pixels(doc.layers().layer_at(4-i).id).pixel(x,y));
            CHECK(decoded[std::size_t(y*w+x)]==std::array<int,4>{px.r,px.g,px.b,px.a});
        }
    }
    if(r.p<info_end)CHECK(r.get(1)==0);
    CHECK(r.p==info_end && r.get(4)==0 && r.p==section_end && r.get(2)==0);
    std::array<std::vector<int>,3> merged;
    for(auto& c:merged)for(int j=0;j<w*h;++j)c.push_back(int(r.get(1)));
    CHECK(r.p==bytes.size());
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        color::Rgba16 px{65535,65535,65535,65535};
        for(unsigned i=1;i<doc.layers().layer_count();++i) {
            auto info=doc.layers().layer_at(i);if(!info.visible)continue;
            auto p=doc.layer_pixels(info.id).pixel(x,y);
            auto s=[&](std::uint16_t v){return std::uint16_t((std::uint32_t(v)*info.opacity+32767u)/65535u);};
            px=color::source_over({s(p.r),s(p.g),s(p.b),s(p.a)},px);
        }
        auto p=color::to_srgb8(px);const auto j=std::size_t(y*w+x);
        CHECK(merged[0][j]==p.r && merged[1][j]==p.g && merged[2][j]==p.b);
    }
}
int main(int argc,char** argv) {
    CHECK(argc==2);
    const fs::path root=argv[1];fs::create_directories(root);
    const auto out=root/"fixture.psd";
    fs::remove(out); // this test owns the fixed fixture in its build directory
    constexpr std::array<LayerModel::InitialLayer,4> ink{{
        {{8,true,65535},"線画🖊"},{{9,true,32768},"彩色"},{{10,false,40000},"非表示"},{{11,true,65535},"空"}
    }};
    RasterSnapshot rs(w,h,ink,9,11,600,0);
    Canvas::Tile line{};line[3*Canvas::side+2]=32768;line[3*Canvas::side+4]=65535;
    rs.insert_tile(8,0,0,line);
    Canvas::Tile hidden{};hidden[Canvas::side+1]=65535;
    rs.insert_tile(10,0,0,hidden);rs.lock_layer(10);
    Document doc(1,std::move(rs));
    Brush brush{1,1,false,TipShape::Round};
    BrushPaint paint;paint.foreground={32768,0,0,32768};
    const auto t=doc.target();
    CHECK(doc.ink(t,{Event::Begin,1,{2,3,65535,true}},brush,paint).verdict==Verdict::Ready);
    CHECK(doc.ink(t,{Event::End,1,{}},brush,paint).committed);
    CHECK(doc.layer_pixels(9).pixel(2,3)==paint.foreground);
    const auto native=checkpoint::encode(doc);
    psd::export_psd(doc,out);
    CHECK(checkpoint::encode(doc)==native);
    auto bytes=read(out);parse_check(doc,bytes);
    CHECK(rejects([&]{psd::export_psd(doc,out);}) && read(out)==bytes);
    CHECK(rejects([&]{psd::export_psd(doc,root/"wrong.png");}));
    const auto live=doc.target();
    CHECK(doc.ink(live,{Event::Begin,2,{4,5,65535,true}},brush,paint).verdict==Verdict::Ready);
    bool busy=false;try{psd::export_psd(doc,root/"busy.psd");}catch(const std::logic_error&){busy=true;}
    CHECK(busy && !fs::exists(root/"busy.psd"));CHECK(doc.ink(live,{Event::Cancel,2,{}}).verdict==Verdict::Ready);
    Document too_large(2,30000,30000);
    bool capped=false;try{psd::export_psd(too_large,root/"excess.psd");}catch(const std::length_error&){capped=true;}
    CHECK(capped && !fs::exists(root/"excess.psd"));
    Document too_wide(3,30001,1);CHECK(rejects([&]{psd::export_psd(too_wide,root/"wide.psd");}));
    CHECK(!fs::exists(root/"wide.psd"));
    for(const auto& entry:fs::directory_iterator(root))CHECK(!entry.path().filename().string().starts_with(".psd-stage-"));
    std::cout<<"PASS: editable PSD layers and alpha, hidden contents, opacity, Unicode, merged pixels, no mutation, no overwrite, preflight caps\n";
}
