// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include <span>
#include <stdexcept>
namespace slopigment::glass {
using Pixel=std::uint32_t; // opaque 0x00RRGGBB UI preview only
inline Pixel blend(Pixel a,Pixel b,unsigned t){
 const unsigned m=0xff00ff,n=0x00ff00;
 return ((((a&m)*(256-t)+(b&m)*t)>>8)&m)|((((a&n)*(256-t)+(b&n)*t)>>8)&n);
}
class Panel {
 struct Texel{int source;unsigned short tint,glow,coverage;};
 int w,h,q,r;
 std::vector<Texel> map;
 std::vector<Pixel> reduced,tmp;
public:
 Panel(int width,int height,int radius):w(width),h(height),q(width/4),r(height/4){
 if(width<16||height<16||width>4096||height>4096||width%4||height%4||radius<4||radius>std::min(w,h)/2)throw std::invalid_argument("surface");
 map.reserve(w*h);reduced.resize(q*r);tmp.resize(q*r);
 for(int y=0;y<h;y++)for(int x=0;x<w;x++){
 float u=x+.5f-w*.5f,v=y+.5f-h*.5f;
 float a=std::max(0.f,std::abs(u)-w*.5f+radius),b=std::max(0.f,std::abs(v)-h*.5f+radius);
 float k=std::sqrt(a*a+b*b),d=radius-k,nx=std::copysign(a,u)/std::max(k,.001f),ny=std::copysign(b,v)/std::max(k,.001f);
 float edge=std::clamp(1-d/9.f,0.f,1.f),bend=edge*edge*7;
 int sx=std::clamp(int((x-bend*nx)/4),0,q-1),sy=std::clamp(int((y-bend*ny)/4),0,r-1);
 auto f=[](float z){return static_cast<unsigned short>(256*std::clamp(z,0.f,1.f));};
 map.push_back({sy*q+sx,f(.67f+.09f*y/h),f((.46f-.16f*nx-.23f*ny)*std::clamp(1.45f-d,0.f,1.f)+.10f*edge),f(d+.5f)});
 }
 }
 void update(std::span<const Pixel> src,std::span<Pixel> dst){
 if(src.size()!=map.size()||dst.size()!=map.size())throw std::invalid_argument("buffer");
 for(int y=0;y<r;y++)for(int x=0;x<q;x++){
 int i=y*4*w+x*4;
 reduced[y*q+x]=blend(blend(src[i],src[i+2],128),blend(src[i+2*w],src[i+2*w+2],128),128);
 }
 for(int pass=0;pass<2;pass++)for(int axis=0;axis<2;axis++){
 int s=axis?q:1;
 for(int y=0;y<r;y++)for(int x=0;x<q;x++){
 int i=y*q+x,j=axis?y:x,e=axis?r:q;
 auto at=[&](int n){return reduced[i+(std::clamp(j+n,0,e-1)-j)*s];};
 tmp[i]=blend(blend(at(-2),at(2),128),blend(at(0),blend(at(-1),at(1),128),160),208);
 }
 reduced.swap(tmp);
 }
 for(size_t i=0;i<map.size();++i){
 auto v=map[i];auto c=blend(reduced[v.source],0x1b1b21,v.tint);
 dst[i]=blend(src[i],blend(c,0xffffff,v.glow),v.coverage);
 }
 }
};
}
