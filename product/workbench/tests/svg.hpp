// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <map>
#include <sstream>

namespace slopigment::studio::workbench::regression {
using RGB=std::uint32_t;
inline std::string color(RGB v) {
    std::string result="#000000";
    for (std::size_t i=6;i>0;--i,v>>=4) result[i]="0123456789abcdef"[v&15];
    return result;
}

inline std::string escaped(View s) {
    std::string out;
    for (const auto ch:s) {
        if (ch==u8'&') out+="&amp;";
        else if (ch==u8'<') out+="&lt;";
        else if (ch==u8'>') out+="&gt;";
        else out+=static_cast<char>(ch);
    }
    return out;
}

// No second layout. Convert the very same opaque GUI bitmaps to compact
// scanline paths. Every text command remains real selectable UTF-8 text.
class Svg {
    std::ostringstream out;
    void rect(Rect r,RGB rgb) {
        out<<"<rect x=\""<<r.x<<"\" y=\""<<r.y<<"\" width=\""<<r.width<<"\" height=\""<<r.height
           <<"\" fill=\""<<color(rgb)<<"\"/>\n";
    }
    void draw(const surface::Draw& d) {
        const auto b=d.bounds;
        if (d.op==surface::Op::Text) {
            out<<"<text x=\""<<b.x+b.width*.5<<"\" y=\""<<b.y+b.height*.85
               <<"\" font-size=\""<<b.height<<"\" fill=\""<<color(d.rgb)<<"\">"
               <<escaped(d.text)<<"</text>\n";
        } else if (d.op==surface::Op::Outline) {
            out<<"<rect x=\""<<b.x+.5<<"\" y=\""<<b.y+.5<<"\" width=\""<<b.width-1
               <<"\" height=\""<<b.height-1<<"\" fill=\"none\" stroke=\""<<color(d.rgb)<<"\"/>\n";
        } else rect(b,d.rgb);
    }
    void images(const std::vector<gui::Bitmap>& layers) {
        out<<"<g shape-rendering=\"crispEdges\">\n";
        struct Runs { std::string d; int x{},y{}; };
        std::map<RGB,Runs> runs;
        for (auto it=layers.begin();it!=layers.end();++it) {
            const auto b=it->bounds;
            CHECK(std::size_t(b.width)*std::size_t(b.height)==it->pixels.size());
            for (auto prev=layers.begin();prev!=it;++prev) {
                const auto a=prev->bounds;
                CHECK(a.x+a.width<=b.x || b.x+b.width<=a.x || a.y+a.height<=b.y || b.y+b.height<=a.y);
            }
            const auto bg=it->pixels.front();
            rect(b,bg);
            for (int y=0;y<b.height;++y) {
                const auto row=it->pixels.data()+y*b.width;
                for (int x=0;x<b.width;) {
                    const int left=x++;
                    while (x<b.width && row[x]==row[left]) ++x;
                    if (row[left]==bg) continue;
                    auto& path=runs[row[left]];
                    const int dx=b.x+left-path.x, dy=b.y+y-path.y;
                    path.d+="m"+std::to_string(dx)+(dy<0?"":" ")+std::to_string(dy)+"h"+std::to_string(x-left);
                    path.x=b.x+x;
                    path.y=b.y+y;
                }
            }
        }
        out<<"<g transform=\"translate(0 .5)\" fill=\"none\" stroke-linecap=\"butt\">\n";
        for (const auto& [rgb,path]:runs)
            out<<"<path stroke=\""<<color(rgb)<<"\" d=\""<<path.d<<"\"/>\n";
        out<<"</g></g>\n";
    }
public:
    std::string render(const gui::Frame& f,Rect bounds) {
        out.imbue(std::locale::classic());
        out<<"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\""<<bounds.width
           <<"\" height=\""<<bounds.height<<"\" viewBox=\"0 0 "<<bounds.width<<" "<<bounds.height
           <<"\" font-family=\"Noto Sans CJK JP, Yu Gothic UI, Hiragino Sans, sans-serif\""
             " text-anchor=\"middle\" xml:lang=\"ja\" xml:space=\"preserve\">\n"
             "<!-- SPDX-License-Identifier: Apache-2.0 -->\n";
        for (const auto& d:f.background) draw(d);
        images(f.images);
        for (const auto& d:f.foreground) draw(d);
        out<<"</svg>\n";
        return out.str();
    }
};
} // namespace slopigment::studio::workbench::regression
