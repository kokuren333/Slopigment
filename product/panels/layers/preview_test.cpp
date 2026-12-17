// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/tests.hpp"
#include "product/workbench/detail.hpp"

namespace slopigment::studio::dockui::layers::tests {
namespace {
using color::Rgba16;
constexpr Rgba16 white{65535,65535,65535,65535};
constexpr Rgba16 black{0,0,0,65535};
constexpr std::size_t center = 10*Image::width+16;

Image current(const Rig& r) {
    const auto image = compose(r.doc,selected_index(r.stack),r.panel.preview());
    CHECK(image);
    return *image;
}

std::uint32_t painted(const View& view, int px, int py) {
    std::uint32_t pixel = 0xffffffffu;
    for (const auto& d : view.paint) {
        const auto b = d.bounds;
        if (!b.contains(px,py)) continue;
        CHECK(d.op != surface::Op::Text);
        if (d.op == surface::Op::Fill || px == b.x || py == b.y ||
            px == right(b)-1 || py == bottom(b)-1) pixel = d.rgb;
    }
    CHECK(pixel <= 0xffffffu);
    return pixel;
}

void blend_modes() {
    Rig r;
    r.draw();
    const auto t = r.doc.target();
    CHECK(!r.workspace.unsaved() && r.panel.preview() == Preview{});
    r.click(r.find(op::mask,0,2));
    const auto base = current(r);
    CHECK(base.pixels[center] == color::from_srgb8({128,138,162,255}));
    r.click(r.find(op::mask,0,0));
    const auto ordinary = current(r);
    CHECK(ordinary.pixels[center] == color::source_over(
          color::from_srgb8({221,146,81,235}),base.pixels[center]));
    r.click(r.find(op::clip));
    const auto clipped = current(r);
    std::size_t fringe = 0, removed = 0;
    for (std::size_t i = 0; i < Image::count; ++i) {
        CHECK(clipped.pixels[i].a == base.pixels[i].a);
        if (!base.pixels[i].a && ordinary.pixels[i].a) {
            CHECK(clipped.pixels[i] == Rgba16{});
            ++removed;
        }
        if (base.pixels[i].a && base.pixels[i].a < 65535) ++fringe;
    }
    CHECK(fringe && removed);
    auto darker = [](Rgba16 a, Rgba16 b) {
        return a.a == b.a && a.r < b.r && a.g < b.g && a.b < b.b;
    };
    for (int scale : {1,2,3}) {
        r.dpi = 96*scale;
        r.area = {201,73,scale*240,scale*360};
        r.draw();
        for (int mode = 0; mode < 3; ++mode) {
            r.click(r.find(op::mode,0,mode));
            const auto sample = current(r).pixels[center];
            if (!mode) CHECK(sample == ordinary.pixels[center]);
            if (mode == 1) CHECK(darker(sample,ordinary.pixels[center]));
            if (mode == 2) CHECK(darker(ordinary.pixels[center],sample));
            const auto color = color::to_srgb8(sample);
            const auto box = r.find(op::source).hit.bounds;
            const auto rgb = painted(r.view,x(box),box.y+20*scale);
            CHECK(rgb == (color.r*65536u+color.g*256u+color.b));
        }
    }
    CHECK(r.doc.target() == t && !r.workspace.unsaved() && !r.doc.undo_depth());
    CHECK(r.stack.layer_count() == 2 && !r.stack.canvas(1).tile_count());
}

void openings() {
    Rig r;
    r.dab(16,10,30);
    r.click(r.find(op::source));
    CHECK(!r.find(op::clip).hit.enabled && r.run(op::clip,0,1).verdict == Verdict::Invalid);
    CHECK(!compose(r.doc,1,{Source::InkPair,blend::Mode::Normal,Mask::White,true}));
    const auto t = r.doc.target();
    const auto depth = r.doc.undo_depth();
    const auto original = current(r);
    const auto all = [](const Image& image, Rgba16 color) {
        return std::ranges::count(image.pixels,color) == Image::count;
    };
    CHECK(all(original,black));
    r.click(r.find(op::mask,0,1));
    CHECK(all(current(r),{32767,32767,32767,65535}));
    r.click(r.find(op::mask,0,2));
    CHECK(all(current(r),white));
    r.click(r.find(op::mask,0,3));
    const auto one = current(r);
    r.click(r.find(op::mask,0,4));
    const auto four = current(r);
    CHECK(one.pixels[center] == white && four.pixels[center] == black);
    CHECK(one.pixels[4*32+10] == black && four.pixels[4*32+10] == white);
    CHECK(std::ranges::count(one.pixels,white) == 64);
    CHECK(std::ranges::count(four.pixels,white) == 64);
    for (const auto* image : {&one,&four}) {
        int sum_x = 0, sum_y = 0;
        for (int y = 0; y < Image::height; ++y) for (int x = 0; x < Image::width; ++x) {
            if (image->pixels[static_cast<std::size_t>(y*Image::width+x)] != white) continue;
            sum_x += x;
            sum_y += y;
        }
        CHECK(2*sum_x == 64*31 && 2*sum_y == 64*19);
    }
    r.click(r.find(op::mask,0,0));
    CHECK(current(r).pixels == original.pixels && r.doc.target() == t);
    CHECK(r.doc.undo_depth() == depth && r.stack.canvas(t.layer).alpha(16,10) == 65535);
}

void clipped_ink() {
    Rig r;
    r.dab(11,10,6,32768);
    r.apply(op::lock,1,1);
    r.apply(op::create);
    r.dab(16,10,30);
    const auto raw = thumbnail(r.stack,1);
    const auto top = thumbnail(r.stack,2);
    r.click(r.find(op::source));
    const auto unclipped = current(r);
    CHECK(std::ranges::count(unclipped.pixels,black) == Image::count);
    r.click(r.find(op::clip));
    const auto result = current(r);
    std::size_t kept{}, outside{}, edge{};
    for (std::size_t i = 0; i < Image::count; ++i) {
        const auto ink = r.stack.canvas(1).alpha(static_cast<int>(i%32),static_cast<int>(i/32));
        CHECK(raw[i] == ink);
        if (!raw[i]) {
            CHECK(result.pixels[i] == white);
            ++outside;
        } else {
            const auto g = static_cast<std::uint16_t>(65535-ink);
            CHECK(result.pixels[i] == Rgba16{g,g,g,65535});
            if (ink < 32768) ++edge;
            ++kept;
        }
    }
    CHECK(kept && outside && edge && r.doc.locked(1));
    r.click(r.find(op::visible,1));
    CHECK(std::ranges::count(current(r).pixels,white) == Image::count);
    r.click(r.find(op::visible,1));
    r.apply(op::opacity,1,32768);
    CHECK(current(r).pixels[center] == Rgba16{49151,49151,49151,65535});
    CHECK(thumbnail(r.stack,1) == raw && thumbnail(r.stack,2) == top);
    r.apply(op::select,1);
    r.draw();
    CHECK(!r.panel.preview().clip && !r.find(op::clip).hit.enabled);
    CHECK(current(r).pixels[0] == white); // White mask cannot add ink.
}

void clipped_ramp() {
    Rig r;
    r.dab(16,10,30);
    r.apply(op::create);
    r.dab(16,10,30);
    r.click(r.find(op::source));
    r.click(r.find(op::clip));
    const auto image = r.find(op::source).hit.bounds;
    std::uint32_t last = 0x1000000;
    for (int step = 0; step <= 16; ++step) {
        const int opacity = (step*65535+8)/16;
        r.apply(op::opacity,1,opacity);
        r.draw();
        const auto value = static_cast<std::uint16_t>(65535-opacity);
        for (const auto& pixel : current(r).pixels)
            CHECK(pixel == Rgba16{value,value,value,65535});
        const auto rgb = painted(r.view,x(image),image.y+20);
        CHECK(rgb == ((value+128u)/257u)*0x010101u && rgb < last);
        last = rgb;
    }
    r.click(r.find(op::clip));
    r.click(r.find(op::visible,2));
    r.apply(op::opacity,1,16001);
    r.apply(op::mode,0,0);
    const auto canvas = r.workspace.composite();
    const auto pair = current(r);
    for (std::size_t i = 0; i < pair.pixels.size(); ++i) {
        CHECK(pair.pixels[i].r == canvas[i] && canvas[i] == 65535-16001);
        CHECK(pair.pixels[i].r == r.stack.sample_gray(static_cast<int>(i%32),static_cast<int>(i/32)));
    }
}

void composite_before_reduction(int w, int h) {
    Rig r(17,w,h);
    r.dab(w/2-6,h/2-3,9);
    r.apply(op::create);
    r.dab(w/2+2,h/2-1,8,45000);
    r.apply(op::opacity,2,51400);
    r.apply(op::source,0,1);
    const auto pair = current(r);
    const auto canvas = r.workspace.composite();
    // Independent reference on a common integer grid. Expand each source
    // pixel to 32x20 subpixels and integrate each w by h output cell.
    for (int y = 0; y < Image::height; ++y) {
        for (int x = 0; x < Image::width; ++x) {
            std::int64_t sum = 0;
            for (int j = y*h; j < (y+1)*h; ++j) for (int i = x*w; i < (x+1)*w; ++i)
                sum += canvas[static_cast<std::size_t>(j/Image::height*w+i/Image::width)];
            const auto v = static_cast<std::uint16_t>((sum+w*h/2)/(w*h));
            CHECK(pair.pixels[static_cast<std::size_t>(y*Image::width+x)] == Rgba16{v,v,v,65535});
        }
    }
}

void sparse_page() {
    integration::Session s(75,32768,32768);
    const auto& doc = s.document();
    CHECK(s.mapped_ink({Event::Begin,8,{85,136,65535,true}},{1,0,false}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,8,{}},{}).committed);
    CHECK(doc.layers().canvas(1).tile_count() == 1);
    const auto pixels = thumbnail(doc.layers(),1);
    const auto pair = compose(doc,1,{Source::InkPair});
    CHECK(pair && pixels.front() > 0 && pair->pixels[0].r == 65535-pixels.front());
    CHECK(std::ranges::count(pair->pixels,white) == Image::count-1);
    CHECK(doc.layers().canvas(1).tile_count() == 1);
}

void committed_thumbnails() {
    Rig r;
    r.apply(op::source,0,1);
    r.draw();
    const auto body = r.find(op::select,1).hit.bounds;
    const auto pic = r.find(op::source).hit.bounds;
    const auto thumbnail_pixel = [&] { return painted(r.view,r.area.x+55,y(body)); };
    const auto preview_pixel = [&] { return painted(r.view,x(pic),pic.y+20); };
    const auto empty = thumbnail_pixel();
    CHECK(empty != 0 && preview_pixel() == 0xffffff);
    CHECK(r.session.mapped_ink({Event::Begin,12,{16,10,65535,true}},{8,0,false}).verdict == Verdict::Ready);
    CHECK(r.doc.drawing() && r.stack.canvas(1).alpha(16,10) == 65535);
    r.draw();
    CHECK(thumbnail_pixel() == empty && preview_pixel() == 0xffffff);
    (void)r.session.capture_lost();
    r.sync();
    CHECK(thumbnail_pixel() == empty && preview_pixel() == 0xffffff);
    r.dab(16,10,8);
    CHECK(thumbnail_pixel() == 0 && preview_pixel() == 0);
    r.click(r.find(op::visible,1));
    CHECK(thumbnail_pixel() == 0 && preview_pixel() == 0xffffff);
    r.click(r.find(op::create));
    CHECK(thumbnail_pixel() == empty);
    CHECK(painted(r.view,r.area.x+55,y(r.find(op::select,1).hit.bounds)) == 0);
}
} // namespace

void previews() {
    blend_modes();
    openings();
    clipped_ink();
    clipped_ramp();
    composite_before_reduction(64,40);
    composite_before_reduction(37,23);
    composite_before_reduction(17,11);
    composite_before_reduction(191,119);
    composite_before_reduction(192,120);
    sparse_page();
    committed_thumbnails();
    std::cout << "Three rendered blend modes, reversible masks, edge alpha and 17 tone steps checked\n";
}
} // namespace slopigment::studio::dockui::layers::tests
