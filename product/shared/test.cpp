// SPDX-License-Identifier: Apache-2.0
#include "product/shared/surface.hpp"
using namespace slopigment::studio::surface;
#define CHECK(x) do{if(!(x))return __LINE__;}while(false)
int main(){
 Overlay o;
 CHECK(!o.route({Event::Down}).consumed);
 CHECK(!o.open({{1,{0,0,1,1}},{1,{0,4,1,1}}}));
 CHECK(o.open({{1,{0,0,20,20}},{2,{20,0,20,20},false},{3,{40,0,20,20}}},42));
 CHECK(o.focus()==1);
 CHECK(o.route({Event::Next}).consumed&&o.focus()==3);
 CHECK(o.route({Event::Activate}).invoke==3);
 CHECK(o.route({Event::Down,20,2,9}).consumed);
 CHECK(!o.route({Event::Up,20,2,9}).invoke);
 CHECK(o.route({Event::Down,0,0,1}).consumed);
 CHECK(!o.route({Event::Up,1,1,2}).invoke);
 CHECK(!o.route({Event::Activate}).invoke);
 CHECK(o.route({Event::Up,19,19,1}).invoke==1);
 CHECK(o.route({Event::Down,0,0,1}).consumed);
 CHECK(o.route({Event::Cancel}).consumed);
 CHECK(!o.route({Event::Up,0,0,1}).invoke);
 CHECK(o.route({Event::Down,200,0,1}).consumed);
 CHECK(o.route({Event::Escape}).dismissed&&!o.active()&&o.focus()==42);
}
