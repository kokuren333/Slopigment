// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#include <cmath>

namespace slopigment::studio::workbench {
namespace {
Pixel blend(Pixel bg, Pixel fg, unsigned coverage) {
    auto channel = [&](int shift) {
        const auto a = (bg >> shift) & 255u, b = (fg >> shift) & 255u;
        return ((a*(255u-coverage)+b*coverage+127u)/255u) << shift;
    };
    return channel(0) | channel(8) | channel(16);
}

struct Point { double x,y; };

// Round-ended strokes, defined on our own 24-unit grid. The distance test
// is confined to the segment's bounding box. Only cache misses rasterize.
class Pen {
    int w, h;
    double unit, radius;
    std::vector<unsigned char> coverage;
    Point last{};
public:
    Pen(int width, int height)
        : w(width), h(height), unit(w/24.), radius(.95*unit),
          coverage(static_cast<std::size_t>(w*h)) {}
    void weight(double width) { radius = width*unit*.5; }
    void move(double x, double y) { last={x,y}; }
    void to(double x, double y) {
        const double x0=last.x*unit, y0=last.y*unit, x1=x*unit, y1=y*unit;
        const double u=x1-x0, v=y1-y0, d=u*u+v*v;
        const int left=std::max(0,int(std::floor(std::min(x0,x1)-radius-1)));
        const int right=std::min(w,int(std::ceil(std::max(x0,x1)+radius+1)));
        const int top=std::max(0,int(std::floor(std::min(y0,y1)-radius-1)));
        const int bottom=std::min(h,int(std::ceil(std::max(y0,y1)+radius+1)));
        for (int j=top;j<bottom;++j) for (int i=left;i<right;++i) {
            const double dx=i+.5-x0, dy=j+.5-y0;
            const double t=d==0 ? 0 : std::clamp((dx*u+dy*v)/d,0.,1.);
            const double a=dx-u*t, b=dy-v*t;
            const double c=std::clamp(radius+.5-std::sqrt(a*a+b*b),0.,1.);
            auto& m=coverage[static_cast<std::size_t>(j*w+i)];
            m=std::max(m,static_cast<unsigned char>(c*255+.5));
        }
        last={x,y};
    }
    void line(std::initializer_list<Point> points) {
        last=*points.begin();
        for (auto p=points.begin()+1;p!=points.end();++p) to(p->x,p->y);
    }
    void curve(double x1,double y1,double x2,double y2,double x3,double y3) {
        const Point p=last;
        const int steps=std::max(8,w/3);
        for (int i=1;i<=steps;++i) {
            const double t=double(i)/steps,s=1.-t;
            to(s*s*s*p.x+3*s*s*t*x1+3*s*t*t*x2+t*t*t*x3,
               s*s*s*p.y+3*s*s*t*y1+3*s*t*t*y2+t*t*t*y3);
        }
    }
    void dot(double x,double y,double diameter) {
        const double saved=radius;
        weight(diameter); move(x,y); to(x,y); radius=saved;
    }
    void circle(double x,double y,double r) {
        const double k=r*.552285;
        move(x+r,y);
        curve(x+r,y+k,x+k,y+r,x,y+r); curve(x-k,y+r,x-r,y+k,x-r,y);
        curve(x-r,y-k,x-k,y-r,x,y-r); curve(x+k,y-r,x+r,y-k,x+r,y);
    }
    void finish(Pixels& out,Pixel fg,Pixel bg) {
        for (const auto c:coverage) out.push_back(blend(bg,fg,c));
    }
};

void glyph(Pen& p,Mark m) {
    switch (m) {
    case Mark::Brand:
        p.weight(3.1);
        p.move(3.5,14); p.curve(5,8,10,4,17,4);
        p.move(5,19); p.curve(10,10,14,14,19,5);
        p.move(7,20); p.curve(14,20,19,16,20.5,10);
        break;
    case Mark::Diameters:
        p.dot(3.5,12,3); p.dot(10,12,5.5); p.dot(19,12,8.5);
        break;
    case Mark::FoldLeft: case Mark::FoldRight: {
        const auto x=[&](int a){return double(m==Mark::FoldLeft?a:24-a);};
        p.line({{x(4),4},{x(4),20}});
        p.line({{x(14),6},{x(8),12},{x(14),18}});
        p.line({{x(9),12},{x(21),12}});
        break;
    }
    case Mark::Brush:
        p.move(8.5,13); p.curve(10,10,18,2.2,20.8,3.2);
        p.curve(21.8,6,14,14,11,15.5);
        p.move(8.5,13); p.curve(3,13,6,18.5,2.5,20.3);
        p.curve(8.6,22,12.1,18.4,11,15.5); p.to(8.5,13);
        p.line({{11.6,9.2},{14.8,12.4}});
        break;
    case Mark::Eraser:
        p.line({{3,14},{14,3},{21,10},{11,20},{9,20},{3,14}});
        p.line({{8,9},{15,16}}); p.line({{11,20},{21,20}});
        break;
    case Mark::Picker:
        p.line({{13,12},{6,19},{3,20},{4,17},{11,10}});
        p.line({{9,7.5},{16.5,15}});
        p.move(12,9); p.to(17,4); p.curve(20,1,23,5,20,8); p.to(15.5,12.5);
        p.line({{5.5,15.7},{8.3,18.2}});
        break;
    case Mark::Hand:
        p.weight(1.7); p.move(8,13); p.to(7,5.2); p.curve(7,3,10,3,10.2,5);
        p.to(10.8,10); p.to(10.8,3.3); p.curve(10.8,1.2,14,1.2,14,3.5);
        p.to(14.1,10); p.to(14.7,4.8); p.curve(15,2.6,18,3.1,17.8,5.3);
        p.to(17.5,11.4); p.to(18.3,8.2); p.curve(18.9,6.2,21.5,6.8,21,9.1);
        p.to(20,15.5); p.curve(19.6,19,17,21.5,13.7,21.5); p.to(12,21.5);
        p.curve(8,21.5,7.5,19.3,3.3,14); p.curve(1.4,11.3,4,10.3,5.4,11.7);
        p.to(8.4,14.7);
        break;
    case Mark::Undo: case Mark::Redo: {
        const auto x=[&](int a){return double(m==Mark::Undo?a:24-a);};
        p.line({{x(9),4},{x(4),9},{x(9),14}});
        p.move(x(4),9); p.to(x(14),9); p.curve(x(22),9,x(22),20,x(14),20); p.to(x(11),20);
        break;
    }
    case Mark::SwapSides:
        p.line({{3,8},{19,8},{15,4}}); p.line({{21,16},{5,16},{9,20}});
        break;
    case Mark::Panels:
        p.line({{2.5,4},{21.5,4},{21.5,20},{2.5,20},{2.5,4}});
        p.line({{7,5},{7,19}}); p.line({{17,5},{17,19}});
        break;
    case Mark::Down: p.line({{6,9},{12,15},{18,9}}); break;
    case Mark::Up: p.line({{6,15},{12,9},{18,15}}); break;
    case Mark::Fit: case Mark::Navigator:
        p.line({{3,9},{3,4},{8,4}}); p.line({{16,4},{21,4},{21,9}});
        p.line({{3,15},{3,20},{8,20}}); p.line({{16,20},{21,20},{21,15}});
        if (m==Mark::Navigator) p.line({{7,9},{17,9},{17,15},{7,15},{7,9}});
        break;
    case Mark::Plus: p.line({{12,5},{12,19}}); [[fallthrough]];
    case Mark::Minus: p.line({{5,12},{19,12}}); break;
    case Mark::Eye:
        p.move(2,12); p.curve(7,3.4,17,3.4,22,12); p.curve(17,20.6,7,20.6,2,12);
        p.dot(12,12,6);
        break;
    case Mark::Hidden:
        p.move(3,10); p.curve(7,17.5,17,17.5,21,10);
        p.line({{6,14},{4,17}}); p.line({{12,15.5},{12,19}}); p.line({{18,14},{20,17}});
        break;
    case Mark::Locked: case Mark::Open:
        p.line({{5,10},{19,10},{19,21},{5,21},{5,10}});
        if (m==Mark::Locked) {
            p.move(8,10); p.to(8,7); p.curve(8,1.4,16,1.4,16,7); p.to(16,10);
        } else {
            p.move(12,10); p.to(12,6.6); p.curve(12,.7,21,.7,21,6.6);
        }
        p.line({{12,14.5},{12,16.5}});
        break;
    case Mark::Layers:
        p.line({{2,8},{12,3},{22,8},{12,13},{2,8}});
        p.line({{3,13},{12,17.5},{21,13}}); p.line({{3,17},{12,21.5},{21,17}});
        break;
    case Mark::AddLayer:
        p.line({{12,20},{4,20},{4,3},{15,3},{20,8},{20,11}});
        p.line({{14,3},{14,9},{20,9}});
        p.line({{17.5,13},{17.5,21}}); p.line({{13.5,17},{21.5,17}});
        break;
    case Mark::Pressure:
        p.line({{3,5},{3,20},{20,20}});
        p.move(4,16); p.curve(16,16,9,5,20,5); p.dot(12,10,4.3);
        break;
    case Mark::Tune:
        p.line({{3,7},{8,7}}); p.line({{13,7},{21,7}}); p.circle(10,7,2.6);
        p.line({{3,17},{11,17}}); p.line({{16,17},{21,17}}); p.circle(14,17,2.6);
        break;
    case Mark::Swatches:
        for(int i:{4,13}) for(int j:{4,13}) {
            const double a=i,b=j;
            p.line({{a,b},{a+6,b},{a+6,b+6},{a,b+6},{a,b}});
        }
        break;
    case Mark::Assistant:
        p.move(5,4); p.to(19,4); p.curve(21,4,21,5,21,7); p.to(21,14);
        p.curve(21,16,20,17,18,17); p.to(12,17); p.to(6,21); p.to(6,17);
        p.curve(4,17,3,16,3,14); p.to(3,7); p.curve(3,5,3,4,5,4);
        for (int x:{8,12,16}) p.dot(x,10.5,2.1);
        break;
    case Mark::Document:
        p.line({{5,3},{14,3},{19,8},{19,21},{5,21},{5,3}}); p.line({{14,3},{14,8},{19,8}});
        break;
    case Mark::Check: p.weight(2.6); p.line({{5,12},{10,17},{19,7}}); break;
    case Mark::Swap:
        p.line({{14,4},{19,4},{19,9}}); p.line({{19,4},{13,10}});
        p.line({{10,20},{5,20},{5,15}}); p.line({{5,20},{11,14}});
        break;
    case Mark::Dot: p.dot(12,12,23); break;
    case Mark::Sample: break;
    }
}

// Same fixed-radius stroke used for ink. A single, repeatable pressure ramp
// makes the diameter comparisons meaningful. No brush engine runs at hover.
constexpr int sw=384,sh=82;
void make_strip(std::vector<std::uint16_t>& out,int diameter) {
    Canvas strip(sw,sh);
    Stroke stroke(strip,{diameter/2});
    for (int x=24;x<=360;x+=2) {
        const double t=(x-24)/336.;
        const double y=44.+12.*std::sin(t*6.1+.3)-7.*std::sin(t*3.2);
        const double force=std::min({1.,t*6.,(1.-t)*4.});
        stroke.append({x,int(y+.5),static_cast<std::uint16_t>(force*65535.),true});
    }
    stroke.finish();
    out.reserve(sw*sh);
    for (int y=0;y<sh;++y) for (int x=0;x<sw;++x) out.push_back(strip.alpha(x,y));
}

void sample(std::vector<std::uint8_t>& out,int w,int h,std::span<const std::uint16_t> strip) {
    const auto positions=[](int n,int size,int source) {
        std::array<int,4> p{};
        for (int i=0;i<4;++i) p[std::size_t(i)]=(8*n+2*i+1)*source/(8*size);
        return p;
    };
    std::vector<std::array<int,4>> columns;
    columns.reserve(std::size_t(w));
    for (int x=0;x<w;++x) columns.push_back(positions(x,w,sw));
    for (int y=0;y<h;++y) {
        const auto rows=positions(y,h,sh);
        for (const auto& column:columns) {
            unsigned sum=0;
            for (int v:rows) for (int u:column) sum+=strip[std::size_t(v*sw+u)];
            out.push_back(static_cast<std::uint8_t>((sum+2056u)/4112u));
        }
    }
}
} // namespace

std::span<const Pixel> Sprites::get(Counters& stats, Mark m,Rect r,Pixel fg,Pixel bg,int value) {
    auto [it,created]=bank.try_emplace(Key{m,r.width,r.height,fg,bg,value});
    auto& data=it->second;
    if (created) {
        data.reserve(pixels(r));
        if (m==Mark::Sample) {
            auto& mask=strips[{r.width,r.height,value}];
            if (mask.empty()) {
                mask.reserve(pixels(r));
                auto& original=originals[value];
                if (original.empty()) { make_strip(original,value); ++stats.brush_strips; }
                sample(mask,r.width,r.height,original);
            }
            for (auto a:mask) data.push_back(blend(bg,fg,a));
        } else {
            Pen pen(r.width,r.height);
            glyph(pen,m);
            pen.finish(data,fg,bg);
            ++stats.symbols;
        }
    }
    return data;
}
} // namespace slopigment::studio::workbench
