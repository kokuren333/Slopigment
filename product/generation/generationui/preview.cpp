// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/generation/livepaint/ink.hpp"
#include "product/workbench/detail.hpp"

namespace slopigment::studio::gui {
namespace {
using color::Rgba16;
using generation::Placement;
using generation::ui::Preview;

Rgba16 pixel(const Placement& p,int x,int y) {
    if (x<0 || y<0 || x>=p.image.width || y>=p.image.height) return {};
    const auto* s = p.image.rgba.data()+4*(std::size_t(y)*p.image.width+x);
    return color::from_srgb8({s[0],s[1],s[2],s[3]});
}

struct Sum {
    std::uint64_t r{},g{},b{},a{};
    void add(Rgba16 p,std::uint64_t w) {
        r+=w*p.r; g+=w*p.g; b+=w*p.b; a+=w*p.a;
    }
    Rgba16 finish(std::uint64_t n) const {
        const auto avg = [=](std::uint64_t v) { return std::uint16_t((v+n/2)/n); };
        return {avg(r),avg(g),avg(b),avg(a)};
    }
};

// The document comparison shares the exact same sampling footprint in
// both views. Composite before filtering so a narrow selection cannot
// tint a neighbouring source pixel. Work only on this bounded display.
template<class Read, class Write>
void sample(Rect to,int w,int h,Read read,Write write) {
    for (int j=0; j<to.height; ++j) for (int i=0; i<to.width; ++i) {
        const int x0=i*w,x1=x0+w,y0=j*h,y1=y0+h;
        Sum first,second;
        for (int y=y0/to.height; y<=(y1-1)/to.height; ++y) {
            const auto wy=std::min(y1,(y+1)*to.height)-std::max(y0,y*to.height);
            for (int x=x0/to.width; x<=(x1-1)/to.width; ++x) {
                const auto wx=std::min(x1,(x+1)*to.width)-std::max(x0,x*to.width);
                read(x,y,std::uint64_t(wx)*wy,first,second);
            }
        }
        const auto n=std::uint64_t(w)*h;
        write(i,j,first.finish(n),second.finish(n));
    }
}

void render(Preview& cache,Rect bounds,int em,const core::Document& doc,
            const Placement& p,api::RequestId id) {
    const int w=doc.layers().width(),h=doc.layers().height();
    const int half=bounds.width/2;
    const auto pane = [&](int x) {
        const auto area=inset({x,bounds.y,half,bounds.height},std::max(3,em/2));
        // A very high DPI or client size must not allocate a desktop-size image.
        return workbench::centered(area,std::min(1280,area.width),std::min(960,area.height));
    };
    const auto paper=workbench::aspect(pane(bounds.x),w,h);
    const auto layer=workbench::aspect(pane(bounds.x+half),p.image.width,p.image.height);
    if (cache.id==id && cache.paper==paper && cache.layer==layer) return;
    cache.id=0;
    cache.paper=paper;
    cache.layer=layer;
    cache.before.resize(workbench::pixels(paper));
    cache.after.resize(cache.before.size());
    cache.checker.resize(workbench::pixels(layer));
    const bool gray=!generation::has_color(doc);
    sample(paper,w,h,[&](int x,int y,std::uint64_t weight,Sum& before,Sum& after) {
        const auto base=generation::composite(doc,x,y);
        const auto ink=pixel(p,x-p.x,y-p.y);
        before.add(base,weight);
        after.add(ink.a ? color::source_over(ink,base) : base,weight);
    },[&](int x,int y,Rgba16 before,Rgba16 after) {
        const auto i=std::size_t(y)*paper.width+x;
        cache.before[i]=livepaint::display_rgb(before,gray);
        cache.after[i]=livepaint::display_rgb(after,false);
    });
    const Rgba16 ground[]{color::from_srgb8({234,234,234,255}),color::from_srgb8({175,175,175,255})};
    const auto cell=std::max(3,em*2/3);
    sample(layer,p.image.width,p.image.height,[&](int x,int y,std::uint64_t weight,Sum& foreground,Sum&) {
        foreground.add(pixel(p,x,y),weight);
    },[&](int x,int y,Rgba16 foreground,Rgba16) {
        const auto bg=ground[(x/cell+y/cell)%2];
        cache.checker[std::size_t(y)*layer.width+x]=livepaint::display_rgb(color::source_over(foreground,bg),false);
    });
    cache.id=id;
}

Rect boundary(Rect paper,Bounds area,int w,int h) {
    const int x=area.left*paper.width/w,y=area.top*paper.height/h;
    const int r=(area.right*paper.width+w-1)/w,b=(area.bottom*paper.height+h-1)/h;
    return {paper.x+x,paper.y+y,r-x,b-y};
}
} // namespace

Frame App::paint_image() {
    Frame frame;
    auto& image=ai_->image_;
    // After this point the modal owns input. Completing the F8 host request
    // before adoption keeps Workbench's invalidation limited to the edit.
    if (const auto request=workbench_->pending()) workbench_->complete(request->token);
    if (!ai_->image_current()) {
        ai_->image_failure(u8"原稿が変わったため、生成画像を破棄しました");
        refresh_ai();
        return paint(true);
    }
    const auto field=ai_->field_;
    try {
        render(image_preview_,field,ai_->text_px(),doc(),*image.candidate,ai_->id());
    } catch (const std::exception&) {
        ai_->image_failure(u8"画像を表示できないため、追加せずに破棄しました");
        refresh_ai();
        return paint(true);
    }
    if (!image.presented && !press_) {
        image.presented=true;
        ai_->controls();
        refresh_ai();
    }
    const auto& view=image_preview_;
    const workbench::Palette palette;
    fill(frame.background,layout_.client,palette.surround);
    fill(frame.background,ai_box_,palette.panel);
    fill(frame.background,field,palette.edge);
    frame.images.push_back({view.paper,image.original ? view.before : view.after});
    frame.images.push_back({view.layer,view.checker});
    const auto area=boundary(view.paper,image.review->request.region,layers().width(),layers().height());
    outline(frame.foreground,inset(area,-2),palette.edge);
    outline(frame.foreground,inset(area,-1),palette.accent);
    frame.left_from=frame.foreground.size();
    frame.left_px=ai_->text_px();
    // The panel's opaque backing is already behind the two image planes.
    frame.foreground.insert(frame.foreground.end(),ai_commands_.begin()+1,ai_commands_.end());
    full_=overlay_changed_=false;
    return frame;
}
} // namespace slopigment::studio::gui
