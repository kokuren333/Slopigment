// SPDX-License-Identifier: Apache-2.0
#include "modules/psd/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <string>

namespace {
using namespace slopigment::studio::psd;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

// Keep the reference independent of the PNG and PSD compositors. One changed
// byte in just the merged image must be detected at its actual (x,y).
void preview_difference() {
    const Rgba8 dots[]{{9,81,13,255},{35,171,255,127},{0,0,0,0},
                       {141,176,8,255},{50,70,190,255},{255,0,0,64}};
    Layer layer{u8"色",0,0,3,2,dots};
    layer.id = 350;
    const Document doc{3,2,{&layer,1},MergedImage::StraightSrgb};
    auto file = write_psd(doc);
    CHECK(write_psd(doc,file.size())==file);
    CHECK(std::get<Bytes>(execute("psd.write",1,WriteRequest{doc}))==file);
    const auto decoded = std::get<ImportedPsd>(execute("psd.read",1,ReadRequest{file}));
    CHECK(decoded.merged_image()==doc.merged && decoded.can_rewrite());
    try { (void)write_psd(doc,file.size()-1); CHECK(false); } catch (const std::length_error&) {}
    const auto original = read_psd(file);
    CHECK(original.can_rewrite() && std::ranges::equal(original.preview(),dots));
    CHECK(std::ranges::equal(original.layers()[0].pixels,dots));
    CHECK(compare_previews(original,read_psd(write_psd(doc)))==Difference{6});
    // Check the actual four independent raw planes in file order.
    auto offset = file.size()-24;
    for (auto channel : {&Rgba8::r,&Rgba8::g,&Rgba8::b,&Rgba8::a})
        for (const auto& p : dots) CHECK(file[offset++]==p.*channel);
    file[file.size()-24+6+4]+=7;
    const auto altered = read_psd(file);
    CHECK(!altered.can_rewrite() && altered.warnings().size()==1);
    CHECK(altered.warnings()[0].code==WarningCode::PreviewMismatch);
    CHECK(altered.layers()[0]==original.layers()[0]);
    const auto difference = compare_previews(original,altered);
    CHECK(difference==Difference{6,1,1,7,7,1,1});
    CHECK(double(difference.absolute_sum)/(difference.pixels*4)==7.0/24);
    CHECK(compare_previews(original,altered,7)==Difference{6,1,0,7,7});
    CHECK(rejects([&]{ (void)replace_layer_pixels(altered,350,dots); }));
    CHECK(std::ranges::equal(altered.original_bytes(),file));
    auto edit = original.layers()[0].pixels;
    edit[4].g+=7;
    const auto changed = read_psd(replace_layer_pixels(original,350,edit));
    CHECK(changed.can_rewrite() && changed.merged_image()==MergedImage::StraightSrgb);
    CHECK(compare_previews(altered,changed)==Difference{6});
    CHECK(replace_layer_pixels(changed,350,dots)==write_psd(doc));
}

void profile_identity() {
    const Rgba8 blue{0,0,255,64};
    const Layer ink{u8"blue",0,0,1,1,{&blue,1}};
    const auto legacy = write_psd({1,1,{&ink,1}});
    const auto straight = write_psd({1,1,{&ink,1},MergedImage::StraightSrgb});
    const auto a = read_psd(legacy), b = read_psd(straight);
    CHECK(a.merged_image()==MergedImage::WhiteMatte && a.preview()[0]==Rgba8{191,191,255,64});
    CHECK(b.merged_image()==MergedImage::StraightSrgb && b.preview()[0]==blue);
    CHECK(a.can_rewrite() && b.can_rewrite() && a.layers()[0]==b.layers()[0]);
    CHECK(compare_previews(a,b)==Difference{1,1,1,382,191,0,0});

    // The extra block lives between the global mask and raw image data.
    // Removing it cannot grant permission to guess the blend convention.
    constexpr std::size_t image = 2+4, tag = 16, length = 34;
    CHECK(straight.size()==legacy.size()+tag && straight.size()>length+4+image+tag);
    const auto pos = straight.size()-image-tag;
    CHECK(std::ranges::equal(std::span(straight).subspan(pos,8),std::string_view("8BIMSlrg")));
    CHECK(straight[length+3]>=tag && straight[length+3]<=255-tag);
    auto unlabelled = straight;
    unlabelled.erase(unlabelled.begin()+pos,unlabelled.begin()+pos+tag);
    unlabelled[length+3]-=tag;
    const auto mismatch=read_psd(unlabelled);
    CHECK(!mismatch.can_rewrite() && mismatch.warnings()[0].code==WarningCode::PreviewMismatch);
    CHECK(mismatch.preview()[0]==blue && mismatch.layers()[0]==b.layers()[0]);
    auto duplicate = straight;
    duplicate.insert(duplicate.begin()+pos,straight.begin()+pos,straight.begin()+pos+tag);
    duplicate[length+3]+=tag;
    const auto conflict = read_psd(duplicate);
    CHECK(!conflict.can_rewrite() && conflict.warnings()[0].code==WarningCode::GlobalTag);
    CHECK(conflict.warnings()[0].message().find(u8"重複")!=std::u8string_view::npos);
    CHECK(std::ranges::equal(conflict.original_bytes(),duplicate));
    auto no_alpha = straight;
    CHECK(no_alpha[42]==255 && no_alpha[43]==255);
    no_alpha[42]=0;
    no_alpha[43]=1; // positive layer count provides no merged transparency
    CHECK(rejects([&]{ (void)read_psd(no_alpha); }));
}

void unsupported_features() {
    const Rgba8 base[]{{17,33,145,255},{0,0,0,0}};
    const Rgba8 patch[]{{255,0,0,20},{0,255,0,200}};
    Layer layers[]{{u8"base",0,0,2,1,base},{u8"hidden",0,0,2,1,patch,false}};
    layers[0].id=5;
    layers[1].id=8;
    const Document doc{2,1,layers,MergedImage::StraightSrgb};
    const auto good = write_psd(doc);
    const auto fail = [&](std::string_view feature) {
        try { (void)write_psd(doc); CHECK(false); }
        catch (const std::invalid_argument& e) {
            CHECK(std::string_view(e.what()).find("layer 2")!=std::string_view::npos);
            CHECK(std::string_view(e.what()).find(feature)!=std::string_view::npos);
        }
    };
    for (auto blend : {BlendMode::Multiply,BlendMode::Screen,static_cast<BlendMode>(42)}) {
        layers[1].blend = blend;
        fail("blend");
    }
    layers[1].blend=BlendMode::Normal;
    layers[1].has_mask=true;
    fail("mask");
    layers[1].has_mask=false;
    layers[1].clipped=true;
    fail("clipping");
    layers[1].clipped=false;
    CHECK(write_psd(doc)==good);
    const auto original = read_psd(good);
    CHECK(original.can_rewrite() && std::ranges::equal(original.preview(),base));
    const auto blocked = [&](const Bytes& file, WarningCode code, std::u8string_view message) {
        const auto copy = read_psd(file);
        CHECK(copy.has_merged_alpha() && !copy.can_rewrite() && !copy.warnings().empty());
        CHECK(std::ranges::equal(copy.original_bytes(),file));
        CHECK(compare_previews(original,copy)==Difference{2});
        const auto w = std::ranges::find(copy.warnings(),code,&Warning::code);
        CHECK(w!=copy.warnings().end() && w->message().find(message)!=std::u8string_view::npos);
        try { (void)replace_layer_pixels(copy,5,base); CHECK(false); }
        catch (const std::invalid_argument& e) {
            CHECK(std::string_view(e.what()).find(std::string(message.begin(),message.end()))!=std::string_view::npos);
        }
    };
    // Replace one known tagged block at a time. Even a hidden layer with
    // unchanged stored pixels must remain read-only when editability is lost.
    const auto tagged = [&](std::string_view key, std::string_view replacement) {
        Bytes file=good;
        const auto pos=std::ranges::find_end(file,key);
        CHECK(!pos.empty() && key.size()==replacement.size());
        std::copy(replacement.begin(),replacement.end(),pos.begin());
        return file;
    };
    blocked(tagged("lyid","levl"),WarningCode::LayerTag,u8"調整");
    blocked(tagged("lyid","SoCo"),WarningCode::LayerTag,u8"塗りつぶし");
    blocked(tagged("lyid","vmsk"),WarningCode::LayerTag,u8"ベクトルマスク");
    blocked(tagged("norm","mul "),WarningCode::BlendMode,u8"合成モード");
    auto extra=good;
    extra[13]=5; // an additional plane is not a second transparency plane
    extra.insert(extra.end(),{0,255});
    blocked(extra,WarningCode::ExtraChannel,u8"追加チャンネル");
    auto future=good;
    const auto marker=std::ranges::search(future,std::string_view("Slrg"));
    CHECK(!marker.empty());
    marker.end()[7]=2;
    blocked(future,WarningCode::GlobalTag,u8"合成方式");
    const auto unsupported = [&](std::size_t offset, Byte value, std::string_view reason,
                                 std::u8string_view hint) {
        auto file = good;
        file[offset] = value;
        try { (void)read_psd(file); CHECK(false); }
        catch (const UnsupportedFormat& e) {
            CHECK(std::string_view(e.what()).find(reason)!=std::string_view::npos);
            CHECK(e.message().find(hint)!=std::u8string_view::npos);
        }
    };
    unsupported(23,16,"8-bit",u8"色深度");
    unsupported(25,4,"CMYK",u8"色版");
    unsupported(25,9,"RGB PSD",u8"カラーモード");
    unsupported(5,2,"version 1",u8"PSB");
    unsupported(good.size()-9,2,"compression",u8"PackBits");
    CHECK(rejects([&]{ (void)write_psd({2,1,layers,static_cast<MergedImage>(73)}); }));
}
} // namespace

void psd_checks() {
    preview_difference();
    profile_identity();
    unsupported_features();
}
