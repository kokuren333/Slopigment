// SPDX-License-Identifier: Apache-2.0
#include "modules/core/psd.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace slopigment::studio::core::psd {
namespace {
namespace fs = std::filesystem;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
using U64 = std::uint64_t;
using color::Rgba16;

void append(Bytes& out, U64 x, unsigned n) {
    while (n) out.push_back(static_cast<Byte>(x >> (8 * --n)));
}
void text(Bytes& out, std::string_view x) { out.insert(out.end(), x.begin(), x.end()); }
void pad(Bytes& out, std::size_t alignment) {
    while (out.size() % alignment) out.push_back(0);
}
std::uint32_t len32(U64 n) {
    if (n > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("PSD v1 section length");
    return static_cast<std::uint32_t>(n);
}
void budget(U64& n, U64 amount) {
    if (n > max_file_bytes || amount > max_file_bytes - n)
        throw std::length_error("PSD export exceeds 512 MiB (raw channels)");
    n += amount;
}
std::uint16_t mul(std::uint16_t a, std::uint16_t b) {
    return static_cast<std::uint16_t>((std::uint32_t(a)*b+32767u)/65535u);
}
Byte alpha8(std::uint16_t a) {
    return static_cast<Byte>((std::uint32_t(a)*255+32767u)/65535u);
}

std::vector<std::uint16_t> utf16(std::string_view name) {
    if (!LayerModel::valid_name(name)) throw std::invalid_argument("PSD layer name is not UTF-8");
    if (name.size() > 4096) throw std::length_error("PSD layer name exceeds 4096 bytes");
    std::vector<std::uint16_t> out;
    for (std::size_t i=0;i<name.size();) {
        auto cp=static_cast<std::uint32_t>(static_cast<unsigned char>(name[i++]));
        if (cp>=0x80) {
            const unsigned n=cp<0xe0?1:cp<0xf0?2:3;
            cp&=(0x7fu>> (n+1));
            for(unsigned j=0;j<n;++j)
                cp=(cp<<6)|(static_cast<unsigned char>(name[i++])&0x3fu);
        }
        if(cp<0x10000) out.push_back(static_cast<std::uint16_t>(cp));
        else {
            cp-=0x10000;
            out.push_back(static_cast<std::uint16_t>(0xd800+(cp>>10)));
            out.push_back(static_cast<std::uint16_t>(0xdc00+(cp&1023)));
        }
    }
    return out;
}
void tag(Bytes& out,std::string_view key,const Bytes& payload) {
    text(out,"8BIM"); text(out,key); append(out,len32(payload.size()),4);
    out.insert(out.end(),payload.begin(),payload.end());
    if(payload.size()%2)out.push_back(0);
}
struct Rect {
    int left{},top{},right{},bottom{};
    [[nodiscard]] int w()const{return right-left;}
    [[nodiscard]] int h()const{return bottom-top;}
    [[nodiscard]] U64 area()const{return U64(w())*h();}
};
Rect content_bounds(LayerPixels pixels,int width,int height) {
    Rect result{width,height,0,0};
    // Native visit avoids counting erased overrides as visible old ink;
    // examine each stored sample, not the full canvas.
    pixels.visit_storage([&](int col,int row,const auto& tile) {
        const int x0=col*LayerPixels::side,y0=row*LayerPixels::side;
        for(int y=y0;y<std::min(height,y0+LayerPixels::side);++y)
            for(int x=x0;x<std::min(width,x0+LayerPixels::side);++x) {
                const auto& p=tile[std::size_t(y-y0)*LayerPixels::side+x-x0];
                std::uint16_t a;
                if constexpr(std::is_same_v<std::remove_cvref_t<decltype(p)>,Rgba16>) a=p.a;
                else a=p;
                if(!a)continue;
                result.left=std::min(result.left,x);
                result.top=std::min(result.top,y);
                result.right=std::max(result.right,x+1);
                result.bottom=std::max(result.bottom,y+1);
            }
    });
    // A transparent one-pixel raster is interoperable even when an app
    // does not preserve zero-sized pixel layers. It changes no visible pixel.
    if(result.right<=result.left || result.bottom<=result.top)return {0,0,1,1};
    return result;
}
struct Layer {
    LayerInfo info;
    Rect box;
    bool locked;
    std::optional<LayerPixels> pixels; // absent = implicit white Paper
    Bytes record;
};
Bytes layer_record(const Layer& layer,std::string_view name) {
    auto units=utf16(name);
    std::string legacy(name);
    if(legacy.size()>255 || std::any_of(legacy.begin(),legacy.end(),[](unsigned char c){return c<32 || c>126;}))
        legacy="Layer "+std::to_string(layer.info.id);
    Bytes extra;
    append(extra,0,4); // no user mask
    append(extra,0,4); // no blend ranges
    append(extra,legacy.size(),1); text(extra,legacy); pad(extra,4);
    Bytes unicode;
    append(unicode,units.size(),4);
    for(auto u:units) append(unicode,u,2);
    append(unicode,0,2); // explicit terminator, outside counted units
    tag(extra,"luni",unicode);
    if(layer.locked) {
        Bytes protection;
        append(protection,7,4); // transparency, composite, position
        tag(extra,"lspf",protection);
    }
    const auto b=layer.box;
    Bytes rec;
    append(rec,b.top,4);append(rec,b.left,4);append(rec,b.bottom,4);append(rec,b.right,4);
    append(rec,4,2);
    for(auto id:{0,1,2,-1}) {
        append(rec,static_cast<std::uint16_t>(id),2);
        append(rec,len32(2+b.area()),4); // raw compression word + bytes
    }
    text(rec,"8BIM");text(rec,"norm");
    append(rec,alpha8(layer.info.opacity),1);append(rec,0,1); // no clipping
    append(rec,(layer.locked?1:0)|(layer.info.visible?0:2)|8,1);append(rec,0,1);
    append(rec,len32(extra.size()),4);
    rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}
Bytes resources(std::uint32_t dpi) {
    Bytes r;
    if(!dpi)return r; // unknown DPI, don't invent
    if(dpi>32767)throw std::invalid_argument("PSD resolution outside fixed-point range");
    text(r,"8BIM");append(r,1005,2);append(r,0,2); // empty padded name
    append(r,16,4);
    for(int i=0;i<2;++i) {
        append(r,U64(dpi)<<16,4);append(r,1,2);append(r,1,2); // pixels/inch, inches
    }
    return r;
}

struct File {
    std::ofstream f;
    explicit File(const fs::path& p) {
        f.exceptions(std::ios::badbit|std::ios::failbit);
        f.open(p,std::ios::binary|std::ios::trunc);
    }
    void write(const Bytes& bytes){write(bytes.data(),bytes.size());}
    void write(const Byte* bytes,std::size_t size) {
        if(size)f.write(reinterpret_cast<const char*>(bytes),static_cast<std::streamsize>(size));
    }
    void zero(unsigned n){const std::array<Byte,6> z{};write(z.data(),n);}
    void number(U64 n,unsigned size){Bytes temp;append(temp,n,size);write(temp);}
    U64 position(){return static_cast<U64>(f.tellp());}
    void seek(U64 n){f.seekp(static_cast<std::streamoff>(n),std::ios::beg);}
    void close(){f.close();}
};
struct Stage {
    fs::path dir;
    explicit Stage(const fs::path& dest) {
        auto parent=dest.parent_path();
        if(parent.empty())parent=".";
        std::random_device random;
        for(int i=0;i<16;++i) {
            auto p=parent/(".psd-stage-"+std::to_string(random())+"-"+std::to_string(random()));
            if(fs::create_directory(p)){dir=std::move(p);return;}
        }
        throw std::runtime_error("could not reserve PSD staging directory");
    }
    ~Stage(){
        std::error_code ec;
        fs::remove(dir/"pending",ec);
        fs::remove(dir,ec);
    }
    void publish(const fs::path& dest) {
        // Never replace a competing destination, including symlinks.
        // Windows same-volume MoveFileW without REPLACE_EXISTING.
        // POSIX hard link creates a new name atomically or fails if occupied.
#ifdef _WIN32
        if(!MoveFileW((dir/"pending").c_str(),dest.c_str()))
            throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"publish new PSD");
#else
        fs::create_hard_link(dir/"pending",dest);
#endif
    }
};

void solid_channels(File& file,U64 area) {
    Bytes white(64*1024,255);
    for(int c=0;c<4;++c) {
        file.number(0,2);
        for(U64 remaining=area;remaining;) {
            const auto n=static_cast<std::size_t>(std::min<U64>(remaining,white.size()));
            file.write(white.data(),n);remaining-=n;
        }
    }
}
void layer_channels(File& file,const Layer& layer) {
    const auto b=layer.box;
    if(!layer.pixels){solid_channels(file,b.area());return;}
    const U64 start=file.position(),channel_size=b.area()+2;
    std::array<Bytes,4> row;
    for(auto& r:row)r.resize(b.w());
    for(int c=0;c<4;++c){file.seek(start+c*channel_size);file.number(0,2);}
    for(int y=b.top;y<b.bottom;++y) {
        for(int x=b.left;x<b.right;++x) {
            auto p=color::to_srgb8(layer.pixels->pixel(x,y));
            const auto i=std::size_t(x-b.left);
            row[0][i]=p.r;row[1][i]=p.g;row[2][i]=p.b;row[3][i]=p.a;
        }
        for(int c=0;c<4;++c){
            file.seek(start+c*channel_size+2+U64(y-b.top)*b.w());
            file.write(row[c]);
        }
    }
    file.seek(start+4*channel_size);
}
void merged(File& file,const std::vector<Layer>& layers,int width,int height) {
    // Planar RGB with one compression word. Composite in linear light,
    // same visibility/opacity and integer round rules as the core CLI.
    file.number(0,2);
    const U64 start=file.position(),area=U64(width)*height;
    constexpr Rgba16 white{65535,65535,65535,65535};
    std::vector<Rgba16> line(width,white);
    std::array<Bytes,3> row;
    for(auto& r:row)r.resize(width);
    for(int y=0;y<height;++y) {
        std::fill(line.begin(),line.end(),white);
        int left=width,right=0;
        // File order is top to bottom, compose from white upward.
        for(auto it=layers.rbegin();it!=layers.rend();++it) {
            const auto& l=*it;
            if(!l.pixels || !l.info.visible || !l.info.opacity || y<l.box.top || y>=l.box.bottom)
                continue;
            left=std::min(left,l.box.left);right=std::max(right,l.box.right);
            for(int x=l.box.left;x<l.box.right;++x) {
                const auto p=l.pixels->pixel(x,y);
                if(!p.a)continue;
                const auto a=l.info.opacity;
                line[x]=color::source_over({mul(p.r,a),mul(p.g,a),mul(p.b,a),mul(p.a,a)},line[x]);
            }
        }
        for(auto& r:row)std::fill(r.begin(),r.end(),255);
        for(int x=left;x<right;++x) {
            if(line[x]==white)continue;
            const auto p=color::to_srgb8(line[x]);
            row[0][x]=p.r;row[1][x]=p.g;row[2][x]=p.b;
        }
        for(int c=0;c<3;++c) {
            file.seek(start+c*area+U64(y)*width);
            file.write(row[c]);
        }
    }
    file.seek(start+3*area);
}
} // namespace

void export_psd(const Document& doc,const std::filesystem::path& path) {
    if(path.extension()!=".psd")throw std::invalid_argument("export requires .psd extension");
    if(fs::exists(fs::symlink_status(path)))throw std::invalid_argument("PSD export refuses overwrite");
    if(doc.drawing())throw std::logic_error("cannot export an in-progress stroke");
    const auto& model=doc.layers();
    const int w=model.width(),h=model.height();
    if(w<1 || h<1 || w>max_side || h>max_side)
        throw std::invalid_argument("PSD v1 dimensions outside 1..30000");
    if(model.layer_count()>1025)
        throw std::length_error("PSD layer count exceeds 1024 editable layers");
    auto image_resources=resources(doc.dpi());
    U64 total=26+4+4+image_resources.size()+4+4+2+4+2;
    // Preflight paper and merged output before inspecting sparse ink layers.
    budget(total,7*U64(w)*h+8);
    std::vector<Layer> layers;
    layers.reserve(model.layer_count());
    U64 info_size=2;
    for(std::size_t i=model.layer_count();i-- > 0;) {
        const auto info=model.layer_at(i);
        Layer l{info,{0,0,w,h},i==0||doc.locked(info.id),std::nullopt,{}};
        std::string name="Paper";
        if(i) {
            l.pixels=doc.layer_pixels(info.id);
            l.box=content_bounds(*l.pixels,w,h);
            name=model.name(info.id);
            if(name.empty())name="Layer "+std::to_string(info.id);
            budget(total,4*l.box.area()+8);
        }
        l.record=layer_record(l,name);
        budget(total,l.record.size());
        info_size+=l.record.size()+4*l.box.area()+8;
        layers.push_back(std::move(l));
    }
    const bool pad_info=info_size%2;
    if(pad_info){budget(total,1);++info_size;}
    const auto section_size=len32(4+info_size+4); // info length + info + global layer mask length
    // Every byte and all 32-bit lengths validated before opening a stage.
    Stage stage(path);
    File file(stage.dir/"pending");
    Bytes header;
    text(header,"8BPS");append(header,1,2);append(header,0,6);
    append(header,3,2);append(header,h,4);append(header,w,4);append(header,8,2);append(header,3,2);
    file.write(header);file.number(0,4); // RGB, no color mode data
    file.number(len32(image_resources.size()),4);file.write(image_resources);
    file.number(section_size,4);file.number(len32(info_size),4);
    file.number(layers.size(),2); // positive layer count, merged RGB has no alpha
    for(const auto& l:layers)file.write(l.record);
    for(const auto& l:layers)layer_channels(file,l);
    if(pad_info)file.zero(1);
    file.number(0,4); // no global mask
    merged(file,layers,w,h);
    if(file.position()!=total)throw std::logic_error("PSD wire size mismatch");
    file.close();
    stage.publish(path);
}
} // namespace slopigment::studio::core::psd
