// SPDX-License-Identifier: Apache-2.0
#include "modules/core/reference_image.hpp"
#include "modules/core/checkpoint.hpp"
#include "verification/reference_fixtures.hpp"
#include "test_support.hpp"
#include <fstream>
#include <iostream>
#include <random>
using namespace slopigment;
using namespace slopigment::studio;
namespace fs=std::filesystem;
using namespace slopigment::studio::core;

struct Temp {
    fs::path p;
    Temp() {
        auto base=fs::temp_directory_path();
        std::random_device r;
        for(int attempt=0;attempt<16;++attempt) {
            auto c=base/fs::u8path("slop-reference-原稿-"+std::to_string(r()));
            if(fs::create_directory(c)){p=c;return;}
        }
        throw std::runtime_error("temp directory collision");
    }
    ~Temp(){std::error_code ec;fs::remove_all(p,ec);}
};
void file(const fs::path& p,std::span<const std::uint8_t> bytes){
    std::ofstream f(p,std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    CHECK(f.good());
}
std::vector<std::uint8_t> bmp(bool top_down,bool rgb32) {
    const unsigned stride=rgb32?8:8;
    std::vector<std::uint8_t> b(54+stride*2);
    b[0]='B';b[1]='M';
    auto put=[&](std::size_t off,std::uint32_t value,unsigned n){
        for(unsigned i=0;i<n;++i)b[off+i]=static_cast<std::uint8_t>(value>>(8*i));
    };
    put(2,b.size(),4);put(10,54,4);put(14,40,4);put(18,2,4);
    put(22,top_down?0xfffffffeu:2u,4);put(26,1,2);put(28,rgb32?32:24,2);
    const unsigned step=rgb32?4:3;
    // top left red, top right green, bottom left blue, bottom right white.
    const auto top=54+(top_down?0:stride), bottom=54+(top_down?stride:0);
    b[top+2]=255;b[top+step+1]=255;
    b[bottom]=255;b[bottom+step]=b[bottom+step+1]=b[bottom+step+2]=255;
    return b;
}
int main() try {
    Temp tmp;
    Document doc(7,140,40);
    auto target=doc.target();
    CHECK(doc.ink(target,{Event::Begin,1,{64,10,65535,true}}).verdict==Verdict::Ready);
    CHECK(doc.ink(target,{Event::End,1,{}}).committed);
    const auto original=doc.target().layer;
    const auto original_pixel=doc.layer_pixels(original).pixel(64,10);
    const auto black=color::Rgba16{0,0,0,65535};
    CHECK(original_pixel==black);
    CHECK(doc.set_locked(doc.target(),true)==Verdict::Ready);
    const auto before=checkpoint::encode(doc);
    const auto path=tmp.p/fs::u8path("参照 画像.bmp");
    for(bool top_down:{false,true})for(bool rgb32:{false,true}){
        auto b=bmp(top_down,rgb32);file(path,b);
        const auto prev=doc.target();
        const auto result=reference_image::import_image(doc,path,63,10);
        CHECK(result.committed && doc.target().layer==original && doc.target().revision==prev.revision+1);
        const auto ref=doc.layers().last_layer_id();
        CHECK(doc.layers().layer_at(1).id==ref && doc.locked(ref) && !doc.layers().layer_at(1).visible);
        CHECK(doc.layers().name(ref)=="Reference" && doc.locked(original));
        auto pixel=doc.layer_pixels(ref);
        if(pixel.pixel(63,10)!=color::from_srgb8({255,0,0,255})) {
            std::cerr<<"BMP top_down="<<top_down<<" rgb32="<<rgb32<<" damage="<<result.damage.left<<","<<result.damage.top<<","<<result.damage.right<<","<<result.damage.bottom<<"\n";
            auto print=[](const color::Rgba16& p){std::cerr<<" ["<<p.r<<","<<p.g<<","<<p.b<<","<<p.a<<"]";};
            for(int yy=9;yy<=12;++yy){for(int xx=62;xx<=65;++xx) print(pixel.pixel(xx,yy));std::cerr<<"\n";}
            std::cerr<<"expected:";print(color::from_srgb8({255,0,0,255}));std::cerr<<"\nBMP pixel bytes: ";
            for(std::size_t ii=54;ii<b.size();++ii)std::cerr<<int(b[ii])<<",";
            std::cerr<<"\n";
        }
        CHECK(pixel.pixel(63,10)==color::from_srgb8({255,0,0,255}));
        CHECK(pixel.pixel(64,10)==color::from_srgb8({0,255,0,255}));
        CHECK(pixel.pixel(63,11)==color::from_srgb8({0,0,255,255}));
        CHECK(pixel.pixel(64,11)==color::from_srgb8({255,255,255,255}));
        CHECK(pixel.pixel(62,10)==color::Rgba16{});
        CHECK(doc.layer_pixels(original).pixel(64,10)==original_pixel);
        CHECK(doc.select_layer(doc.target(),ref)==Verdict::Ready);
        CHECK(doc.ink(doc.target(),{Event::Begin,1,{63,10,65535,true}}).verdict==Verdict::Invalid);
        CHECK(doc.undo(doc.target()).verdict==Verdict::Invalid);
        CHECK(doc.select_layer(doc.target(),original)==Verdict::Ready);
    }
    const auto png=tmp.p/fs::u8path("参照.png");file(png,reference_png);
    CHECK(reference_image::import_image(doc,png,63,15,LayerPosition::Top).committed);
    const auto png_id=doc.layers().last_layer_id();
    CHECK(doc.layer_pixels(png_id).pixel(64,15)==color::from_srgb8({0,255,0,128}));
    CHECK(doc.layer_pixels(png_id).pixel(63,16)==color::Rgba16{});
    const auto jpg=tmp.p/fs::u8path("参照.jpg");file(jpg,reference_jpeg);
    CHECK(reference_image::import_image(doc,jpg,0,0).committed);
    const auto jpg_id=doc.layers().last_layer_id();
    const auto actual=color::to_srgb8(doc.layer_pixels(jpg_id).pixel(0,0));
    CHECK(actual.r>=230 && actual.g>=20 && actual.g<=40 && actual.b<=30 && actual.a==255);
    auto saved=checkpoint::encode(doc);
    auto reopened=checkpoint::decode(saved,8);
    CHECK(reopened->locked(jpg_id) && !reopened->layers().layer_at(1).visible);
    CHECK(reopened->target().layer==original && reopened->layer_pixels(original).pixel(64,10)==black);
    CHECK(checkpoint::encode(*reopened)==saved);
    auto b=bmp(false,false); b.resize(55);file(path,b);
    try{(void)reference_image::import_image(doc,path,0,0);CHECK(false);}catch(const std::invalid_argument&){}
    CHECK(checkpoint::encode(doc)==saved);
    file(path,bmp(false,false));
    try{(void)reference_image::import_image(doc,path,139,0);CHECK(false);}catch(const std::invalid_argument&){}
    CHECK(checkpoint::encode(doc)==saved);
    Document tight(9,140,40,HistoryLimits{1,1024});
    const auto unchanged=checkpoint::encode(tight);
    const auto failure=reference_image::import_image(tight,path,63,10);
    CHECK(!failure.committed && failure.history_limit_exceeded && checkpoint::encode(tight)==unchanged);
    std::cout<<"PASS protected reference layers BMP24/32 both row orders, PNG alpha, JPEG, Unicode path, persistence, malformed and budget failures\n";
} catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
