// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>
namespace slopigment::studio::generation {
Placement fit(const Request& req, gui::RgbaImage src, int dw,int dh) {
    const auto [l,t,r,b]=req.region;
    const int w=src.width, h=src.height;
    if (!req.target.document || !req.target.layer || dw>32768 || dh>32768 ||
        l<0 || t<0 || r<=l || b<=t || r>dw || b>dh ||
        w<=0 || h<=0 || w>32768 || h>32768 || w>16777216/h ||
        src.rgba.size()!=std::size_t(w)*h*4)
        throw std::invalid_argument("invalid generated layer or placement");
    // Center at native resolution unless it would clip. Uniform scale down only.
    const int rw=r-l,rh=b-t;
    int nw=w,nh=h;
    if (w>rw || h>rh) {
        if (w*rh>=h*rw) { nw=rw; nh=std::max(1,(h*rw+w/2)/w); }
        else { nh=rh; nw=std::max(1,(w*rh+h/2)/h); }
    }
    const int x=l+(rw-nw)/2,y=t+(rh-nh)/2;
    if (w==nw && h==nh) return {req.target,x,y,std::move(src)};
    gui::RgbaImage dst{nw,nh,{}};
    dst.rgba.reserve(std::size_t(nw)*nh*4);
    // Box integration in premultiplied linear space avoids dark transparent edges.
    for (int j=0;j<nh;++j) for (int i=0;i<nw;++i) {
        const int x0=i*w,x1=x0+w,y0=j*h,y1=y0+h;
        std::uint64_t red=0,green=0,blue=0,alpha=0;
        for(int v=y0/nh;v<=(y1-1)/nh;++v) for(int u=x0/nw;u<=(x1-1)/nw;++u) {
            const auto weight=std::uint64_t(std::min(x1,(u+1)*nw)-std::max(x0,u*nw))*
                (std::min(y1,(v+1)*nh)-std::max(y0,v*nh));
            const auto* p=&src.rgba[(std::size_t(v)*w+u)*4];
            const auto c=color::from_srgb8({p[0],p[1],p[2],p[3]});
            red+=weight*c.r;green+=weight*c.g;blue+=weight*c.b;alpha+=weight*c.a;
        }
        const auto n=std::uint64_t(w)*h;
        auto avg=[n](std::uint64_t a){return std::uint16_t((a+n/2)/n);};
        const auto c=color::to_srgb8({avg(red),avg(green),avg(blue),avg(alpha)});
        dst.rgba.insert(dst.rgba.end(),{c.r,c.g,c.b,c.a});
    }
    return {req.target,x,y,std::move(dst)};
}
}
