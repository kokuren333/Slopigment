// SPDX-License-Identifier: Apache-2.0
#include "pressure.hpp"
#include "test_support.hpp"
using namespace slopigment;
int main() {
    PressureTrial t;
    using R=PressureTrial::Result;
    for (unsigned i=0;i<=1024;++i) CHECK(PressureCurve{}.apply(i)==i);
    auto line=[&](unsigned v) {
        t.add(0,true);
        t.add(1024,true);
        for (int i=0;i<5;i++) t.add(v,true);
        return t.endLine();
    };
    CHECK(line(0)==R::shortLine);
    CHECK(line(1024)==R::lowRange);
    t.add(0,false);
    CHECK(line(100)==R::unavailable);
    CHECK(t.lines()==0);
    CHECK(line(100)==R::next);
    CHECK(line(100)==R::lowRange);
    CHECK(t.lines()==1);
    for (int i=0;i<20;i++) t.add(900,true);
    t.clearLine();
    CHECK(line(310)==R::next);
    CHECK(line(720)==R::ready);
    auto c=t.candidate;
    CHECK(c.valid() && c.apply(100)==205 && c.apply(310)==512 && c.apply(720)==922);
    CHECK(c.apply(0)==0 && c.apply(1024)==1024);
    for (unsigned i=1;i<=1024;++i) CHECK(c.apply(i)>=c.apply(i-1) && c.apply(i)>0);
    c.points={0,512,700};
    CHECK(!c.valid() && c.apply(400)==400);
    c.fixed=true;
    CHECK(c.apply(0)==0 && c.apply(1)==1024);
}
