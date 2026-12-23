// SPDX-License-Identifier: Apache-2.0
#include "modules/core/reference_image.hpp"
#include <algorithm>
#include <iterator>
#include <fstream>
#include <memory>
#include <limits>
#include <stdexcept>

// In-memory only, deliberately restrict the vendored decoder to PNG/JPEG.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 32768
#include "third_party/stb/stb_image.h"

namespace slopigment::studio::core::reference_image {
namespace {
struct Image { int w{}, h{}; std::vector<std::uint8_t> rgba; };
[[noreturn]] void invalid(const char* why) { throw std::invalid_argument(why); }
void check_fit(const Document& doc, int x, int y, int w, int h) {
    const auto dw=doc.layers().width(), dh=doc.layers().height();
    if(w<=0 || h<=0 || w>dw || h>dh || x<0 || y<0 || x>dw-w || y>dh-h ||
       std::size_t(w)>max_pixels/std::size_t(h)) invalid("reference does not fit image/document limits");
}
std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if(!f) throw std::ios::failure("cannot open reference");
    const auto n=f.tellg();
    if(n<=0 || static_cast<std::uint64_t>(n)>max_file_bytes)
        throw std::length_error("reference file size limit");
    std::vector<std::uint8_t> out(static_cast<std::size_t>(n));
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(out.data()),static_cast<std::streamsize>(out.size())) ||
       f.peek()!=std::char_traits<char>::eof() || f.bad())
        throw std::ios::failure("cannot read complete reference");
    return out;
}
std::uint32_t le(std::span<const std::uint8_t> bytes,std::size_t offset,unsigned n) {
    if(offset>bytes.size() || n>bytes.size()-offset) invalid("truncated BMP header");
    std::uint32_t v=0;for(unsigned i=0;i<n;++i)v|=std::uint32_t(bytes[offset+i])<<(i*8);
    return v;
}
Image bmp(const Document& doc,std::span<const std::uint8_t> bytes,int x,int y) {
    const auto size=le(bytes,2,4), off=le(bytes,10,4), dib=le(bytes,14,4);
    if((size && size!=bytes.size()) || dib<40 || dib>bytes.size()-14 ||
       off<14ULL+dib || off>bytes.size() || le(bytes,26,2)!=1 || le(bytes,30,4)!=0)
        invalid("unsupported or malformed BMP");
    const auto raw_width=le(bytes,18,4), raw_height=le(bytes,22,4);
    // Read the BMP two's-complement height sign bit explicitly. Keep row
    // orientation independent of the magnitude calculation on all compilers.
    const bool top_down=(raw_height & 0x80000000u)!=0;
    const auto magnitude=top_down ? (0u-raw_height) : raw_height;
    if(raw_width>static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
       magnitude>static_cast<std::uint32_t>(std::numeric_limits<int>::max())) invalid("invalid BMP dimensions");
    const int width=static_cast<int>(raw_width), height=static_cast<int>(magnitude);
    const auto bits=le(bytes,28,2);
    if(bits!=24 && bits!=32) invalid("BMP must be 24/32-bit BI_RGB");
    check_fit(doc,x,y,width,height);
    const auto bpp=bits/8;
    const auto stride=(std::uint64_t(width)*bpp+3)&~3ULL;
    if(stride*height>bytes.size()-off) invalid("truncated BMP pixels");
    Image out{width,height,std::vector<std::uint8_t>(std::size_t(width)*height*4)};
    for(int v=0;v<height;++v) {
        const auto row=off+stride*(top_down?v:height-1-v);
        for(int u=0;u<width;++u) {
            const auto src=static_cast<std::size_t>(row+u*bpp), dst=(std::size_t(v)*width+u)*4;
            out.rgba[dst]=bytes[src+2];out.rgba[dst+1]=bytes[src+1];out.rgba[dst+2]=bytes[src];
            // In BI_RGB 32-bit BMP this high byte is reserved, not alpha.
            out.rgba[dst+3]=255;
        }
    }
    return out;
}
Image compressed(const Document& doc,std::span<const std::uint8_t> bytes,int x,int y) {
    int w=0,h=0,c=0;
    // The encoded size is capped before int conversion. The header dimensions
    // are validated against the document, area and decode limits before load.
    const auto n=static_cast<int>(bytes.size());
    if(!stbi_info_from_memory(bytes.data(),n,&w,&h,&c)) invalid("invalid PNG/JPEG reference header");
    check_fit(doc,x,y,w,h);
    const int expected_w=w,expected_h=h;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(bytes.data(),n,&w,&h,&c,4), &stbi_image_free);
    if(!pixels || w!=expected_w || h!=expected_h) invalid("invalid PNG/JPEG reference pixels");
    return {w,h,std::vector<std::uint8_t>(pixels.get(),pixels.get()+std::size_t(w)*h*4)};
}
}
Result import_image(Document& doc,const std::filesystem::path& path,int x,int y,
                    LayerPosition position) {
    if(doc.drawing()) return {Verdict::Busy};
    const auto target=doc.target();
    const auto bytes=read_file(path);
    if(bytes.size()<2) invalid("unsupported reference format");
    const bool is_bmp=bytes[0]=='B' && bytes[1]=='M';
    const std::uint8_t png_magic[]{137,80,78,71,13,10,26,10};
    const bool is_png=bytes.size()>=sizeof(png_magic) &&
        std::equal(std::begin(png_magic),std::end(png_magic),bytes.begin());
    const bool is_jpeg=bytes[0]==255 && bytes[1]==216;
    if(!is_bmp && !is_png && !is_jpeg) invalid("unsupported reference format");
    auto image=is_bmp?bmp(doc,bytes,x,y):compressed(doc,bytes,x,y);
    return doc.accept_rgba8(target,x,y,image.w,image.h,image.rgba,position,true);
}
}
