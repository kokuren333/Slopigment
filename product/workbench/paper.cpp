// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#ifdef SLOPIGMENT_GENERATION_UI
#include "product/generation/colorproject/view.hpp"
#endif

namespace slopigment::studio::workbench {
namespace {
using Tap = Paper::Tap;

#ifdef SLOPIGMENT_GENERATION_UI
// A cancelled first color mark often returns to untouched paper. The
// white point agrees in both display curves and needs no full reraster.
bool blank_ink(const LayerModel& layers) {
    for (std::size_t i=1;i<layers.layer_count();++i) {
        const auto row=layers.layer_at(i);
        if (row.visible && row.opacity && layers.canvas(row.id).tile_count()) return false;
    }
    return true;
}

// Workbench images are opaque 0xRRGGBB. Quantize the linear composite
// once, after filtering. The mono raster never initializes this table.
Pixel display(unsigned r,unsigned g,unsigned b) {
    static const auto srgb=[] {
        std::array<std::uint8_t,65536> table{};
        for (unsigned i=0;i<table.size();++i)
            table[i]=color::to_srgb8({std::uint16_t(i),0,0,65535}).r;
        return table;
    }();
    return Pixel(srgb[r])<<16 | Pixel(srgb[g])<<8 | srgb[b];
}
#endif

int center(int dst, int source, int width) {
    return mul(2*dst+1,source,2*width);
}

// Box filter on reduction. On enlargement the sample is between source
// centres. Always derive weights from the full destination, even on a patch.
Tap taps(int q,int source,int target) {
    if (source>target) {
        const auto left=std::int64_t(q)*source, right=left+source;
        const int a=int(left/target), b=int((right-1)/target);
        return {a,b,int(std::int64_t(a+1)*target-left),int(right-std::int64_t(b)*target),
                target,source};
    }
    const int total=target*2;
    const auto u=std::clamp<std::int64_t>(std::int64_t(2*q+1)*source-target,
                                          0,std::int64_t(total)*(source-1));
    const int a=int(u/total), rest=int(u%total);
    const int wb=int((std::int64_t(rest)*65536+total/2)/total);
    return {a,rest ? a+1 : a,65536-wb,wb,0,65536};
}

int weight(Tap t,int i) { return i==t.a ? t.wa : i==t.b ? t.wb : t.step; }

// Exact division rounded to a 16-bit average, one divisor per axis. For
// d <= 65536 the reciprocal overestimates by < 2^-48. The biased sum is
// below 65536*d and the possible error is < 1/d, even at the largest d.
struct Average {
    std::uint64_t factor;
    unsigned bias;
    explicit Average(unsigned d) : factor(((1ull<<48)+d-1)/d),bias(d/2) {}
    unsigned operator()(unsigned value) const {
        return static_cast<unsigned>(((value+bias)*factor)>>48);
    }
};

Rect project_change(Rect r, Bounds doc, Bounds changed) {
    if (changed.empty() || !r.visible()) return {};
    const auto start=[](int edge,int from,int to) {
        return mul(std::max(0,edge-1),to,from);
    };
    const auto end=[](int edge,int from,int to) {
        return std::min(to,1+mul(std::min(edge+1,from),to,from));
    };
    const int x=start(changed.left,doc.right,r.width), y=start(changed.top,doc.bottom,r.height);
    return {r.x+x,r.y+y,end(changed.right,doc.right,r.width)-x,end(changed.bottom,doc.bottom,r.height)-y};
}
} // namespace

std::optional<rendering::DocumentPixel> Layout::pixel_at(int x, int y) const {
    if (!visible.contains(x,y)) return {};
    return rendering::DocumentPixel{center(x-paper.x,document_width,paper.width),
                                    center(y-paper.y,document_height,paper.height)};
}

Paper::Paper(Session& s,Counters& counters)
    : session(s), stats(counters),
      all{0,0,s.document().layers().width(),s.document().layers().height()}, pending(all),source(all) {
    // Bound the extra gray backing to 32 MiB. Large pages stream scanlines.
    const auto n=std::size_t(all.right)*std::size_t(all.bottom);
    if (n<=16*1024*1024) gray.resize(n,65535);
    else scanline.resize(static_cast<std::size_t>(all.right));
    map.dirty=all;
}

Bounds Paper::footprint(LayerId layer) const {
    const auto it=known.find(layer);
    return it==known.end() ? all : it->second;
}

Bounds Paper::clip(Bounds b) const {
    return {std::max(0,b.left),std::max(0,b.top),std::min(b.right,all.right),std::min(b.bottom,all.bottom)};
}

void Paper::invalidate(Bounds b,LayerId layer) {
    b=clip(b);
    if (b.empty()) return;
    pending.include(b);
    source.include(b);
    map.dirty.include(b);
    if (layer) {
        if (auto it=thumbs.find(layer);it!=thumbs.end()) it->second.dirty.include(b);
    }
}

void Paper::update() {
    if (source.empty()) return;
#ifdef SLOPIGMENT_GENERATION_UI
    if (colored || generation::has_color(session.document())) {
        update_color();
        if (colored || source.empty()) return;
    }
#endif
    // A new document has no allocated ink tiles. Avoid walking every
    // blank layer on first exposure. Never infer this from history depth.
    if (source.left==0 && source.top==0 && source.right==all.right && source.bottom==all.bottom) {
        const auto& layers=session.document().layers();
        bool empty=!preview && !session.workspace().comparing();
        for (std::size_t i=1;empty && i<layers.layer_count();++i) {
            const auto row=layers.layer_at(i);
            if (row.visible && row.opacity && layers.canvas(row.id).tile_count()) empty=false;
        }
        if (empty) {
            if (!solid) std::fill(gray.begin(),gray.end(),65535);
            solid=true;
            source={};
            return;
        }
    }
    solid=false;
    if (!gray.empty()) {
        const auto b=session.render({all,gray,static_cast<std::size_t>(all.right)},source,all,preview);
        stats.source_pixels+=std::uint64_t(b.right-b.left)*std::uint64_t(b.bottom-b.top);
    }
    source={};
}

#ifdef SLOPIGMENT_GENERATION_UI
void Paper::update_color() {
    const auto& doc=session.document();
    const bool next=generation::has_color(doc);
    const auto width=std::size_t(all.right);
    if (next!=colored) {
        // Keep one document backing (up to 32 MiB). On a format change
        // reuse unaffected linear samples, including a mid-stroke promotion
        // or its cancellation. Gray16 and sRGB have distinct display curves.
        if (!next && !preview && !session.workspace().comparing() && blank_ink(doc.layers())) {
            solid=true;
            source={};
        }
        if (!solid) pending=map.dirty=all;
        const auto count=width*std::size_t(all.bottom);
        if (next) {
            if (count<=4*1024*1024) {
                rgb.resize(count,{65535,65535,65535,65535});
                if (!solid)
                    for (std::size_t i=0;i<count;++i) rgb[i]={gray[i],gray[i],gray[i],65535};
            } else rgb_line.resize(width);
            // Workspace::composite() is a Gray16-only API. It must not
            // expose a stale or desaturated document to a file adapter.
            std::vector<std::uint16_t>().swap(gray);
        } else {
            if (count<=16*1024*1024) {
                gray.resize(count,65535);
                if (!solid) {
                    if (rgb.empty()) source=all;
                    else for (std::size_t i=0;i<count;++i) gray[i]=rgb[i].r;
                }
            }
            std::vector<color::Rgba16>().swap(rgb);
            std::vector<color::Rgba16>().swap(rgb_line);
        }
        colored=next;
    }
    if (!colored) return;
    solid=false;
    if (!rgb.empty()) {
        const auto* overlay=session.preview_ink(preview);
        for (int y=source.top;y<source.bottom;++y) {
            auto* dst=rgb.data()+std::size_t(y)*width;
            for (int x=source.left;x<source.right;++x) dst[x]=colorproject::display(doc,x,y,overlay);
        }
        stats.source_pixels+=std::uint64_t(source.right-source.left)*std::uint64_t(source.bottom-source.top);
    }
    source={};
}

void Paper::sample_color(Rect r,Rect area,Pixels& out,int offset,int stride) {
    const int w=all.right,h=all.bottom;
    if (!rgb.empty() && w==r.width && h==r.height) {
        for (int j=0;j<area.height;++j) {
            const auto* row=rgb.data()+(area.y-r.y+j)*w+(area.x-r.x);
            auto* dst=out.data()+offset+j*stride;
            for (int i=0;i<area.width;++i) dst[i]=display(row[i].r,row[i].g,row[i].b);
        }
        return;
    }
    columns.resize(std::size_t(area.width));
    for (int i=0;i<area.width;++i) columns[std::size_t(i)]=taps(area.x-r.x+i,w,r.width);
    rgb_row.resize(columns.size());
    totals.resize(columns.size());
    const Average horizontal(unsigned(columns.front().divisor));
    const Average vertical(unsigned(h>r.height ? h:65536));
    const auto* overlay=rgb.empty() ? session.preview_ink(preview) : nullptr;
    int saved=-1;
    const auto row_at=[&](int v) {
        if (saved==v) return;
        saved=v;
        const color::Rgba16* row;
        if (rgb.empty()) {
            const auto left=columns.front().a,right=columns.back().b;
            for (int u=left;u<=right;++u)
                rgb_line[std::size_t(u)]=colorproject::display(session.document(),u,v,overlay);
            stats.source_pixels+=std::size_t(right-left+1);
            row=rgb_line.data();
        } else row=rgb.data()+std::size_t(v)*std::size_t(w);
        auto* dst=rgb_row.data();
        for (auto x:columns) {
            unsigned red=0,green=0,blue=0;
            for (int k=x.a;k<=x.b;++k) {
                const auto scale=unsigned(weight(x,k));
                red+=scale*row[k].r; green+=scale*row[k].g; blue+=scale*row[k].b;
            }
            *dst++={std::uint16_t(horizontal(red)),std::uint16_t(horizontal(green)),
                    std::uint16_t(horizontal(blue)),65535};
        }
    };
    for (int j=0;j<area.height;++j) {
        const auto y=taps(area.y-r.y+j,h,r.height);
        std::fill(totals.begin(),totals.end(),std::array<unsigned,3>{});
        for (int v=y.a;v<=y.b;++v) {
            row_at(v);
            const auto scale=unsigned(weight(y,v));
            for (std::size_t i=0;i<columns.size();++i) {
                totals[i][0]+=rgb_row[i].r*scale;
                totals[i][1]+=rgb_row[i].g*scale;
                totals[i][2]+=rgb_row[i].b*scale;
            }
        }
        auto* dst=out.data()+offset+j*stride;
        for (const auto& pixel:totals)
            *dst++=display(vertical(pixel[0]),vertical(pixel[1]),vertical(pixel[2]));
    }
}
#endif

Rect Paper::project(const Layout& l) const {
#ifdef SLOPIGMENT_GENERATION_UI
    if (!pending.empty() && !solid && colored!=generation::has_color(session.document()) &&
        (!colored || preview || session.workspace().comparing() || !blank_ink(session.document().layers())))
        return l.visible;
#endif
    return intersect(project_change(l.paper,all,pending),l.visible);
}

void Paper::sample(Rect r,Rect area,Pixels& out,int offset,int stride) {
    update();
#ifdef SLOPIGMENT_GENERATION_UI
    if (colored) return sample_color(r,area,out,offset,stride);
#endif
    if (solid) {
        for (int j=0;j<area.height;++j)
            std::fill_n(out.data()+offset+j*stride,area.width,0xffffffu);
        return;
    }
    const int w=all.right, h=all.bottom;
    if (!gray.empty() && w==r.width && h==r.height) {
        for (int j=0;j<area.height;++j) {
            auto row=gray.data()+(area.y-r.y+j)*w+(area.x-r.x);
            auto dst=out.data()+offset+j*stride;
            for (int i=0;i<area.width;++i) dst[i]=((row[i]+128u)/257u)*0x10101u;
        }
        return;
    }
    columns.resize(static_cast<std::size_t>(area.width));
    for (int i=0;i<area.width;++i)
        columns[static_cast<std::size_t>(i)]=taps(area.x-r.x+i,all.right,r.width);
    if (!gray.empty() && w<=r.width && h<=r.height) {
        // Q16 fractions. Each interpolation fits in uint32_t, including
        // the rounding bias. No division by a variable per output pixel.
        const auto mix=[](unsigned a,unsigned b,unsigned t) {
            return (a*(65536u-t)+b*t+32768u)>>16;
        };
        for (int j=0;j<area.height;++j) {
            const Tap y=taps(area.y-r.y+j,h,r.height);
            const auto v=static_cast<unsigned>(y.wb);
            const auto* up=gray.data()+y.a*w;
            const auto* down=gray.data()+y.b*w;
            auto dst=out.data()+offset+j*stride;
            for (int i=0;i<area.width;++i) {
                const auto& x=columns[static_cast<std::size_t>(i)];
                const auto u=static_cast<unsigned>(x.wb);
                const auto a=mix(up[x.a],up[x.b],u);
                const auto b=mix(down[x.a],down[x.b],u);
                dst[i]=((mix(a,b,v)+128u)/257u)*0x10101u;
            }
        }
        return;
    }
    // Consecutive output rows share the last input row. Keep its horizontal
    // 16-bit averages, including when the backing is streamed. Quantize once.
    row_values.resize(columns.size());
    int saved=-1;
    const Average horizontal(static_cast<unsigned>(columns.front().divisor));
    const Average vertical(static_cast<unsigned>(h>r.height ? h:65536));
    const auto row_at=[&](int v) {
        if (saved==v) return;
        saved=v;
        const std::uint16_t* src{};
        if (gray.empty()) {
            const Bounds row{0,v,all.right,v+1};
            const Bounds part{columns.front().a,v,columns.back().b+1,v+1};
            (void)session.render({row,scanline,scanline.size()},part,part,preview);
            stats.source_pixels+=std::size_t(part.right-part.left);
            src=scanline.data();
        } else src=gray.data()+std::size_t(v)*std::size_t(all.right);
        auto* result=row_values.data();
        for (const auto& x:columns) {
            unsigned sum=src[x.a]*static_cast<unsigned>(x.wa)+src[x.b]*static_cast<unsigned>(x.wb);
            for (int k=x.a+1;k<x.b;++k) sum+=src[k]*static_cast<unsigned>(x.step);
            *result++=horizontal(sum);
        }
    };
    for (int j=0;j<area.height;++j) {
        const Tap y=taps(area.y-r.y+j,h,r.height);
        auto dst=out.data()+offset+j*stride;
        const auto* values=row_values.data();
        row_at(y.a);
        for (int i=0;i<area.width;++i) dst[i]=values[i]*static_cast<unsigned>(y.wa);
        for (int v=y.a+1;v<=y.b;++v) {
            row_at(v);
            const auto wy=static_cast<unsigned>(weight(y,v));
            for (int i=0;i<area.width;++i) dst[i]+=values[i]*wy;
        }
        for (int i=0;i<area.width;++i) dst[i]=((vertical(dst[i])+128u)/257u)*0x10101u;
    }
}

void Paper::image(Frame& frame,const Layout& l,Rect area,bool force) {
    area=intersect(area,l.visible);
    if (!area.visible()) return;
    const auto p=l.paper;
    const auto relative=[&](Rect r) { r.x-=p.x; r.y-=p.y; return r; };
    const Rect next=relative(l.visible);
    const bool same_scale=!force && raster_width==p.width && raster_height==p.height;
    const auto intersection=same_scale ? intersect(next,cached) : Rect{};
    auto calculate=[&](Pixels& dst,Rect output,Rect part) {
        if (!part.visible()) return;
        const int offset=(part.y-output.y)*output.width+part.x-output.x;
        sample({0,0,p.width,p.height},part,dst,offset,output.width);
        stats.canvas_pixels+=pixels(part);
    };
    const auto copy=[](Pixels& dst,Rect to,const Pixels& src,Rect from,Rect part) {
        for (int y=part.y;y<bottom(part);++y) {
            const int di=(y-to.y)*to.width+part.x-to.x;
            const int si=(y-from.y)*from.width+part.x-from.x;
            std::copy_n(src.data()+si,part.width,dst.data()+di);
        }
    };
    if (area!=l.visible) {
        const Rect local=relative(area);
        patch.resize(pixels(area));
        calculate(patch,local,local);
        // Keep the retained view correct for the next pan, including Cancel.
        if (same_scale && next==cached) copy(scaled,cached,patch,local,local);
        else cached={};
        frame.images.push_back({area,patch});
        return;
    }
    if (!intersection.visible()) {
        scaled.resize(pixels(next));
        calculate(scaled,next,next);
    } else {
        if (next!=cached) {
            const auto a=intersection;
            patch.resize(pixels(next));
            copy(patch,next,scaled,cached,a);
            calculate(patch,next,{next.x,next.y,next.width,a.y-next.y});
            calculate(patch,next,{next.x,bottom(a),next.width,bottom(next)-bottom(a)});
            calculate(patch,next,{next.x,a.y,a.x-next.x,a.height});
            calculate(patch,next,{right(a),a.y,right(next)-right(a),a.height});
            scaled.swap(patch);
        }
        if (!pending.empty()) calculate(scaled,next,intersect(intersection,relative(project(l))));
    }
    cached=next;
    raster_width=p.width;
    raster_height=p.height;
    frame.images.push_back({area,scaled});
}

void Paper::thumbnail(Frame& frame,Rect r,LayerId layer,int checker) {
    if (!r.visible()) return;
    auto& thumb=layer ? thumbs[layer] : map;
#ifdef SLOPIGMENT_GENERATION_UI
    // A stroke can promote an existing ink layer, even if it only touches
    // one tile. Switch the entire thumbnail between ink RMS and RGBA means.
    const bool rgba=layer && session.document().layer_pixels(layer).is_color();
    if (thumb.colored!=rgba) {
        thumb.colored=rgba;
        thumb.dirty=all;
    }
#endif
    if (thumb.size.width!=r.width || thumb.size.height!=r.height) {
        thumb.size={0,0,r.width,r.height};
        thumb.rgb.resize(pixels(r));
        thumb.dirty=all;
    }
    if (!thumb.dirty.empty()) {
        ++stats.thumbnails;
#ifdef SLOPIGMENT_GENERATION_UI
        if (!layer) update(); // the display curve may have changed
#endif
        const Rect a=project_change(thumb.size,all,thumb.dirty);
        if (!layer) {
            sample(thumb.size,a,thumb.rgb,a.y*r.width+a.x,r.width);
#ifdef SLOPIGMENT_GENERATION_UI
        } else if (rgba) {
            const auto plane=session.document().layer_pixels(layer);
            const color::Rgba16 ground[]{color::from_srgb8({241,241,241,255}),
                                         color::from_srgb8({214,214,214,255})};
            for (int j=a.y;j<bottom(a);++j) for (int i=a.x;i<right(a);++i) {
                const int x=mul(i,all.right,r.width), y=mul(j,all.bottom,r.height);
                const int w=std::max(1,mul(i+1,all.right,r.width)-x);
                const int h=std::max(1,mul(j+1,all.bottom,r.height)-y);
                const int nx=std::min(w,20),ny=std::min(h,20);
                unsigned red=0,green=0,blue=0,alpha=0;
                for (int t=0;t<ny;++t) for (int u=0;u<nx;++u) {
                    const auto p=plane.pixel(x+center(u*ny+t,w,nx*ny),y+center(t*nx+nx-1-u,h,nx*ny));
                    red+=p.r; green+=p.g; blue+=p.b; alpha+=p.a;
                }
                const auto mean=[n=unsigned(nx*ny)](unsigned v) { return std::uint16_t((v+n/2)/n); };
                const auto p=color::source_over({mean(red),mean(green),mean(blue),mean(alpha)},
                                                ground[(i/checker+j/checker)%2]);
                thumb.rgb[std::size_t(j*r.width+i)]=display(p.r,p.g,p.b);
            }
#endif
        } else {
            // Thumbnail shows this layer's raw ink, even when the layer is
            // hidden. Opacity belongs to compositing and is labelled separately.
            const auto& plane=session.document().layers().canvas(layer);
            const auto ink=footprint(layer);
            const int budget_x=std::clamp(640/r.width,6,20);
            const int budget_y=std::clamp(360/r.height,6,20);
            for (int j=a.y;j<bottom(a);++j) for (int i=a.x;i<right(a);++i) {
                const int x=mul(i,all.right,r.width), y=mul(j,all.bottom,r.height);
                const int w=std::max(1,mul(i+1,all.right,r.width)-x);
                const int h=std::max(1,mul(j+1,all.bottom,r.height)-y);
                const int nx=std::min(w,budget_x),ny=std::min(h,budget_y);
                // RMS keeps fine lines legible over the checker without
                // changing uniform alpha. Never use this on the art or map.
                std::uint64_t squares=0;
                if (plane.tile_count() && x<ink.right && y<ink.bottom && x+w>ink.left && y+h>ink.top) {
                    // Stagger the sample positions so one fine horizontal
                    // or vertical line cannot fall between every row/column.
                    // The pattern depends on geometry only, never on damage.
                    for (int t=0;t<ny;++t) for (int u=0;u<nx;++u) {
                        const int sx=x+center(u*ny+t,w,nx*ny);
                        const int sy=y+center(t*nx+nx-1-u,h,nx*ny);
                        const auto v=std::uint64_t(plane.alpha(sx,sy));
                        squares+=v*v;
                    }
                }
                const auto coverage=static_cast<unsigned>(std::sqrt(double(squares)/(nx*ny))+.5);
                const auto bg=((i/checker+j/checker)%2) ? 214u : 241u;
                const auto value=bg*(65535u-coverage);
                thumb.rgb[static_cast<std::size_t>(j*r.width+i)]=((value+32767u)/65535u)*0x10101u;
            }
        }
        thumb.dirty={};
    }
    frame.images.push_back({r,thumb.rgb});
}

void Paper::prune(const std::vector<Item>& rows) {
    // Opening a folded dock must not resample the stack. Retain a bounded
    // working set across pages and drop off-screen rows under pressure.
    if (thumbs.size()<=24) return;
    std::erase_if(thumbs,[&](const auto& pair) {
        return std::none_of(rows.begin(),rows.end(),[&](const Item& row) {
            return row.binding==ux::Id{Part::Select,pair.first};
        });
    });
}
} // namespace slopigment::studio::workbench
