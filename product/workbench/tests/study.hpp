// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <cmath>

// Small original ink fixture. Every mark goes through the same common session
// as interactive ink. There is no illustration layer in the SVG writer.
namespace slopigment::studio::workbench::regression {
struct Point { double x,y; };
inline void study(Session& s,Workspace& ui) {
    const auto draw=[&](int radius,int count,auto point,double strength=1.) {
        for (int j=0;j<=count;++j) {
            const double t=double(j)/count;
            const auto [x,y]=point(t);
            const double pressure=strength*(.78+.19*std::sin(5*t+1));
            Sample a{int(x+.5),int(y+.5),static_cast<std::uint16_t>(65535*pressure),true};
            CHECK(s.mapped_ink({j?Event::Move:Event::Begin,1,a},{radius}).verdict==Verdict::Ready);
        }
        CHECK(s.mapped_ink({Event::End,1,{}},{}).committed);
    };
    const auto twig=[&](Point a,Point b,Point c,int width,double opacity) {
        draw(width,57,[&](double t) {
            const double v=1.-t;
            return Point{v*v*a.x+2*t*v*b.x+t*t*c.x,v*v*a.y+2*t*v*b.y+t*t*c.y};
        },opacity);
    };
    // A light construction pass, later hidden with the ordinary eye command.
    twig({320,942},{746,744},{1458,345},2,.3);
    twig({625,830},{738,533},{828,210},2,.3);
    ui.sync();
    CHECK(ui.activate(gui::NewLayer).committed);
    CHECK(ui.activate({ux::Part::Eye,1}).committed);
    twig({317,966},{727,751},{863,702},5,.95);
    twig({320,958},{659,792},{856,696},2,.89);
    twig({860,702},{1091,503},{1368,354},3,1.);
    twig({847,705},{1129,465},{1320,377},1,.6);
    twig({634,804},{599,715},{618,609},2,.79);
    twig({727,760},{859,669},{884,489},2,.9);
    twig({797,728},{836,727},{870,775},1,.82);
    twig({970,612},{1048,631},{1105,712},2,.97);
    twig({1128,498},{1168,434},{1154,342},1,.87);
    twig({1218,440},{1260,472},{1324,517},2,.89);
    twig({1368,354},{1401,328},{1423,294},2,.75);
    twig({1382,341},{1422,330},{1452,307},1,.79);
    struct Leaf { Point p; double length, angle, range; };
    constexpr Leaf leaves[]{{{618,609},221,-.75,.93},{{884,489},276,-.21,1.02},
        {{1154,342},193,.5,.9},{{1324,517},222,1.44,.92},
        {{1105,712},227,2.13,.99},{{870,775},146,2.82,.95}};
    for (int pass=0;pass<2;++pass) {
        if (pass) {
            ui.sync();
            CHECK(ui.activate(gui::NewLayer).committed);
            CHECK(ui.activate({ux::Part::Lock,2}).committed);
        }
        for (const auto& [p,length,angle,range]:leaves) {
            auto locate=[&](double t,double u) {
                const double phase=angle+t*2;
                const double edge=1.-.14*t*t-.24*std::exp(-std::abs(19*t))
                    +.018*std::sin(21*t+angle)+.011*std::sin(45*t+phase)+.006*std::sin(110*t);
                const double d=u*length*edge;
                const double a=angle+t*range*(.62+.38*u)+.15*std::sin(3.1*u)*std::cos(phase);
                return Point{p.x+d*std::sin(a),p.y-d*std::cos(a)};
            };
            if (!pass) {
                draw(1,194,[&](double t){return locate(2*t-1,1.);},1.);
                for (int sign:{-1,1}) draw(2,60,[&](double t){return locate(sign,t);},.9);
            } else {
                for (int k=-10;k<=10;++k) {
                    const double a=k/11.;
                    draw(1,35,[&](double t){return locate(a,.03+.95*t);},.45+.15*std::cos(k*1.7));
                    if (k%2==0)
                        draw(1,21,[&](double t){return locate(a+t*.047,.56+.41*t);},.34);
                }
            }
        }
    }
    ui.sync();
    CHECK(ui.command(gui::Opacity75).committed);
    CHECK(ui.activate(gui::Size8).verdict==Verdict::Ready);
    CHECK(ui.activate(Tone+2).verdict==Verdict::Ready);
    ui.wheel(1);
    ui.key({Key::Escape});
}
} // namespace slopigment::studio::workbench::regression
