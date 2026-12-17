// SPDX-License-Identifier: Apache-2.0
#include "glass.hpp"
#include <chrono>
#include <cstdio>
#include <random>
using namespace slopigment::glass;
using Clock=std::chrono::steady_clock;
volatile Pixel result;
int main(){
 for(auto [w,h]:{std::pair{384,80},std::pair{320,720},std::pair{1920,1080}}){
 std::vector<Pixel>a(w*h),b(a),c(a);std::mt19937 gen(52);
 for(auto& p:a)p=gen()&0xffffff;
 auto t0=Clock::now();Panel p(w,h,20);
 printf("%dx%d init %.3f ms\n",w,h,std::chrono::duration<double,std::milli>(Clock::now()-t0).count());
 for(bool cached:{false,true}){
 std::vector<double> v;
 for(int i=-10;i<120;i++){
 a[gen()%a.size()]^=0x7f;
 auto t=Clock::now();
 if(cached)std::copy(b.begin(),b.end(),c.begin());else p.update(a,b);
 auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-t).count();
 result=(cached?c:b)[gen()%b.size()];
 if(i>=0)v.push_back(elapsed);
 }
 std::sort(v.begin(),v.end());printf("%s p50 %.4f p95 %.4f ms\n",cached?"copy":"update",v[60],v[113]);
 }
 }
}
