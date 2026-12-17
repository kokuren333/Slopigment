// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "test_support.hpp"
using namespace slopigment::studio;
int main(){
    std::vector<std::uint8_t> png{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,13,73,68,65,84,120,156,99,248,207,192,0,70,0,14,250,2,254,245,30,76,169,0,0,0,0,73,69,78,68,174,66,96,130};
    auto src=gui::read_rgba_png(png);
    CHECK(src.width==2 && src.height==1);
    CHECK(src.rgba==std::vector<std::uint8_t>({255,0,0,255,0,0,255,0}));
    CHECK(rejects([&]{(void)gui::read_png(png);}));
    generation::Request r{{7,0,1},{2,3,10,8},"test","model","low",true};
    auto a=generation::fit(r,src,10,8);
    CHECK(a.target==r.target && a.x==5 && a.y==5 && a.image.rgba==src.rgba);
    r.region={0,0,1,1};
    auto b=generation::fit(r,src,10,8);
    CHECK(b.image.rgba==std::vector<std::uint8_t>({255,0,0,128}));
    r.region={0,0,11,1};
    CHECK(rejects([&]{(void)generation::fit(r,src,10,8);}));
    png[45]^=1;
    CHECK(rejects([&]{(void)gui::read_rgba_png(png);}));
}
