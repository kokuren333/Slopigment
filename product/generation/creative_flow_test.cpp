// SPDX-License-Identifier: Apache-2.0
#include "product/generation/creative_flow.hpp"
#include <cstdlib>
using namespace slopigment::studio::creative;
namespace slopigment::studio::creative {
void validate(const Job&) {}
}
static void check(bool b){if(!b) std::abort();}
int main(){
    Job j{}; j.request.target={9,7,3}; j.request.region={0,0,1,1}; j.request.prompt="paint";
    Scope a{j.request.target,1,true},b{j.request.target,2,true};
    Flow f;
    check(!f.prepare(j,{a.target,1,false}));
    check(f.prepare(j,a)); j.request.prompt.clear();
    check(f.confirmation() && f.confirmation()->request.prompt=="paint");
    const auto first=f.approve(a).value();
    check(!f.approve(a)); f.discard();
    Response r{Proposal{{a.target,0,0,{1,1,{0,0,0,255}}},j.mode,j.request.region},{}};
    check(f.prepare(j,a)); const auto next=f.approve(a).value();
    check(!f.receive(first,a,r) && f.phase()==Phase::Running);
    check(f.receive(next,a,r) && f.phase()==Phase::Review && f.preview());
    f.displayed(a);check(f.phase()==Phase::Compared);
    f.observe(b);check(!f.preview() && f.phase()==Phase::Idle);
    check(f.prepare(j,b));auto last=f.approve(b).value();
    r.proposal->layer.x=1;check(!f.receive(last,b,r) && !f.preview());
}
