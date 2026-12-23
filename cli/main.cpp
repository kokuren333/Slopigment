// SPDX-License-Identifier: Apache-2.0
#include "modules/core/checkpoint.hpp"
#include "modules/core/psd.hpp"
#include "modules/core/reference_image.hpp"
#include "modules/animation/checkpoint.hpp"
#include "modules/animation/render.hpp"
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace slopigment;
using namespace slopigment::studio;
namespace fs = std::filesystem;
namespace {
constexpr std::size_t max_line = 1024 * 1024;
using Args = std::vector<std::string>;
std::string json(std::string_view s, bool valid_utf8 = false) {
    static constexpr char h[] = "0123456789abcdef";
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { r += '\\'; r += static_cast<char>(c); }
        else if (c < 32 || (c >= 127 && !valid_utf8)) {
            // All CLI diagnostics are ASCII. Escape arbitrary system-error bytes
            // to keep even a native codepage error valid JSON.
            r += "\\u00"; r += h[c >> 4]; r += h[c & 15];
        } else r += static_cast<char>(c);
    }
    return r + "\"";
}
[[noreturn]] void invalid(const char* s) { throw std::invalid_argument(s); }
bool space(char c) { return c==' ' || c=='\t' || c=='\r'; }
Args tokenize(std::string_view s) {
    Args a;
    for (std::size_t i=0; i<s.size();) {
        while (i<s.size() && space(s[i])) ++i;
        if (i==s.size() || s[i]=='#') break;
        std::string t;
        if (s[i]=='"') {
            ++i;
            while (i<s.size() && s[i]!='"') t+=s[i++];
            if (i==s.size()) invalid("unterminated quote");
            ++i;
            if(i<s.size() && !space(s[i])) invalid("expected space after quote");
        } else {
            while(i<s.size() && !space(s[i])) {
                if(s[i]=='"') invalid("unexpected quote");
                t+=s[i++];
            }
        }
        if(t.find('\0')!=std::string::npos) invalid("NUL not supported");
        a.push_back(std::move(t));
    }
    return a;
}
template<class T> T number(std::string_view s, T lo, T hi) {
    T v{};
    const auto r=std::from_chars(s.data(),s.data()+s.size(),v);
    if(s.empty() || r.ec != std::errc{} || r.ptr!=s.data()+s.size() || v<lo || v>hi)
        invalid("number outside allowed range");
    return v;
}
int integer(std::string_view s,int lo,int hi) { return number<int>(s,lo,hi); }
bool flag(std::string_view s) { return integer(s,0,1)!=0; }
void exact(const Args& a,std::size_t n) { if(a.size()!=n) invalid("wrong argument count"); }
std::string_view verdict(Verdict v) {
    switch(v) { case Verdict::Ready:return "ready"; case Verdict::Busy:return "busy";
        case Verdict::Stale:return "stale"; case Verdict::Invalid:return "invalid"; }
    return "unknown";
}
void ready(Verdict v) {
    if(v!=Verdict::Ready) throw std::runtime_error("core rejected: "+std::string(verdict(v)));
}
void result(core::Result r) {
    if(r.history_limit_exceeded) throw std::runtime_error("history budget exceeded");
    ready(r.verdict);
}
core::ColorCapacity capacity(std::string_view s) {
    if(s=="standard")return core::ColorCapacity::Standard;
    if(s=="a4")return core::ColorCapacity::A4Dense;
    invalid("capacity must be standard or a4");
}
fs::path path(const std::string& s) {
    if(s.empty()) invalid("empty path");
    return fs::u8path(s);
}
std::string boolean(bool x) { return x?"true":"false"; }
void u16(std::ostream& o,std::uint16_t x) {
    o.put(static_cast<char>(x&255));o.put(static_cast<char>(x>>8));
}
void u32(std::ostream& o,std::uint32_t x) {
    u16(o,static_cast<std::uint16_t>(x));u16(o,static_cast<std::uint16_t>(x>>16));
}
std::uint16_t mul(std::uint16_t a,std::uint16_t b) {
    return static_cast<std::uint16_t>((static_cast<std::uint32_t>(a)*b+32767u)/65535u);
}
color::Rgba16 composite(const core::Document& d,int x,int y) {
    color::Rgba16 value{65535,65535,65535,65535};
    for(std::size_t i=1;i<d.layers().layer_count();++i) {
        const auto layer=d.layers().layer_at(i);
        if(!layer.visible || !layer.opacity)continue;
        const auto p=d.layer_pixels(layer.id).pixel(x,y);
        value=color::source_over({mul(p.r,layer.opacity),mul(p.g,layer.opacity),mul(p.b,layer.opacity),mul(p.a,layer.opacity)},value);
    }
    return value;
}
std::string pixel_json(color::Rgba16 p) {
    return "["+std::to_string(p.r)+","+std::to_string(p.g)+","+std::to_string(p.b)+","+std::to_string(p.a)+"]";
}
// BMP is a dependency-free, native Windows-viewable *flattened* preview.
// Editable state is always the separate SLCR checkpoint.
template<class Fill>
void write_bmp(int w,int h,const fs::path& p,Fill fill) {
    if(p.extension()!=L".bmp") invalid("export requires .bmp suffix");
    if(fs::exists(p)) invalid("export refuses to overwrite existing file");
    const std::uint64_t stride=(static_cast<std::uint64_t>(w)*3+3)&~3ULL, bytes=stride*h;
    if(bytes+54>std::numeric_limits<std::uint32_t>::max())invalid("BMP too large");
    std::ofstream o(p,std::ios::binary);
    if(!o)throw std::runtime_error("cannot create BMP");
    try {
        o.write("BM",2);u32(o,static_cast<std::uint32_t>(bytes+54));u32(o,0);u32(o,54);
        u32(o,40);u32(o,static_cast<std::uint32_t>(w));u32(o,static_cast<std::uint32_t>(h));
        u16(o,1);u16(o,24);u32(o,0);u32(o,static_cast<std::uint32_t>(bytes));
        u32(o,0);u32(o,0);u32(o,0);u32(o,0);
        std::vector<char> row(static_cast<std::size_t>(stride));
        std::vector<color::Rgba16> pixels(static_cast<std::size_t>(w));
        for(int y=h-1;y>=0;--y) {
            fill(y,std::span<color::Rgba16>(pixels));
            for(int x=0;x<w;++x) {
                const auto p=pixels[static_cast<std::size_t>(x)];
                const auto c=color::to_srgb8(color::source_over(p,{65535,65535,65535,65535}));
                const auto i=static_cast<std::size_t>(x)*3;
                row[i]=static_cast<char>(c.b);row[i+1]=static_cast<char>(c.g);row[i+2]=static_cast<char>(c.r);
            }
            o.write(row.data(),static_cast<std::streamsize>(row.size()));
            if(!o)throw std::runtime_error("BMP write failed");
        }
        o.close();if(!o)throw std::runtime_error("BMP close failed");
    }catch(...) {
        o.close(); std::error_code ec; fs::remove(p,ec); throw;
    }
}
void bmp(const core::Document& d,const fs::path& p) {
    struct View { core::LayerPixels pixels; std::uint16_t opacity; };
    std::vector<View> views;
    for(std::size_t i=1;i<d.layers().layer_count();++i) {
        const auto l=d.layers().layer_at(i);
        if(l.visible&&l.opacity)views.push_back({d.layer_pixels(l.id),l.opacity});
    }
    write_bmp(d.layers().width(),d.layers().height(),p,[&](int y,std::span<color::Rgba16> row) {
        for(std::size_t x=0;x<row.size();++x) {
            color::Rgba16 v{65535,65535,65535,65535};
            for(const auto& l:views) {
                const auto px=l.pixels.pixel(static_cast<int>(x),y);
                v=color::source_over({mul(px.r,l.opacity),mul(px.g,l.opacity),mul(px.b,l.opacity),mul(px.a,l.opacity)},v);
            }
            row[x]=v;
        }
    });
}
struct Session {
    std::unique_ptr<core::Document> d;
    std::unique_ptr<animation::Timeline> timeline;
    std::optional<animation::CelTarget> selection;
    std::uint64_t next_id=1;
    Brush brush{};
    core::BrushPaint paint{};
    static std::uint64_t positive(std::string_view s) {return number<std::uint64_t>(s,1,std::numeric_limits<std::uint64_t>::max());}
    static std::uint64_t nonnegative(std::string_view s) {return number<std::uint64_t>(s,0,std::numeric_limits<std::uint64_t>::max());}
    static animation::Frame frame(std::string_view s) {return number<animation::Frame>(s,0,std::numeric_limits<animation::Frame>::max());}
    animation::Timeline& anim() {if(!timeline)invalid("no timeline; use anim-new or anim-open");return *timeline;}
    std::optional<animation::CelTarget> current_cel() const {
        if(!timeline||!selection)return std::nullopt;
        const auto current=timeline->target_at(selection->track,selection->frame);
        if(!current||current->cel!=selection->cel)return std::nullopt;
        return current;
    }
    animation::CelTarget cel() const {
        const auto current=current_cel();
        if(!current)invalid("no exposed cel selected; use anim-select");
        return *current;
    }
    const core::Document& doc() {
        if(timeline)return *timeline->document(cel().cel);
        if(!d)invalid("no document; use new or open");return *d;
    }
    std::uint64_t id(std::uint64_t count=1) {
        if(!count||count>std::numeric_limits<std::uint64_t>::max()-next_id)invalid("document ID limit");
        const auto first=next_id;next_id+=count;return first;
    }
    std::string state() const {
        std::string s;
        const core::Document* x=d.get();
        if(timeline) {
            s=",\"timeline\":"+std::to_string(timeline->id())+",\"layout_revision\":"+std::to_string(timeline->revision());
            if(const auto c=current_cel()) {
                s+=",\"track\":"+std::to_string(c->track)+",\"frame\":"+std::to_string(c->frame)+",\"cel\":"+std::to_string(c->cel);
                x=timeline->document(c->cel);
            }
        }
        if(!x)return s;
        return s+",\"document\":"+std::to_string(x->target().document)+
               ",\"revision\":"+std::to_string(x->target().revision)+
               ",\"layer\":"+std::to_string(x->target().layer)+
               ",\"undo\":"+std::to_string(x->undo_depth())+
               ",\"redo\":"+std::to_string(x->redo_depth());
    }
    static bool guarded(std::string_view op) {
        return op=="stroke"||op=="select-edit"||op=="undo"||op=="redo"||op=="layer-new"||
            op=="layer-select"||op=="layer-lock"||op=="layer-visible"||op=="layer-opacity"||
            op=="save"||op=="export"||op=="layer-name"||op=="export-psd"||op=="reference";
    }
    std::string timeline_info() {
        const auto& t=anim();const auto f=t.rate();
        std::string s=",\"width\":"+std::to_string(t.width())+",\"height\":"+std::to_string(t.height())+
            ",\"frames\":"+std::to_string(t.frame_count())+",\"fps_num\":"+std::to_string(f.numerator)+
            ",\"fps_den\":"+std::to_string(f.denominator)+",\"tracks\":[";
        bool first=true;
        for(auto id:t.track_ids()) {
            if(!first)s+=",";first=false;
            const auto role=*t.role(id);
            s+="{\"id\":"+std::to_string(id)+",\"role\":"+json(role==animation::TrackRole::Background?"background":
                role==animation::TrackRole::Character?"character":"effects")+",\"exposures\":[";
            bool begin=true;
            for(const auto& [key,e]:*t.exposures(id)) {
                if(!begin)s+=",";begin=false;
                s+="{\"begin\":"+std::to_string(e.frames.begin)+",\"end\":"+std::to_string(e.frames.end)+",\"cel\":"+std::to_string(e.cel)+"}";
            }
            s+="]}";
        }
        s+="],\"cels\":[";first=true;
        for(auto id:t.cel_ids()) {
            if(!first)s+=",";first=false;
            s+="{\"id\":"+std::to_string(id)+",\"protected\":"+boolean(t.protected_cel(id))+
               ",\"capacity\":"+json(t.document(id)->color_capacity()==core::ColorCapacity::A4Dense?"a4":"standard")+"}";
        }
        return s+"]";
    }
    std::string timeline_command(const Args& a) {
        const auto& op=a[0];
        if(op=="anim-new") {
            exact(a,6);timeline=std::make_unique<animation::Timeline>(id(),integer(a[1],1,32768),integer(a[2],1,32768),
                frame(a[3]),animation::Rate{frame(a[4]),frame(a[5])});
            d.reset();selection.reset();brush={};paint={};return "";
        }
        if(op=="anim-open") {
            if(a.size()!=2&&a.size()!=3)invalid("anim-open path [standard|a4]");
            const auto c=a.size()==3?capacity(a[2]):core::ColorCapacity::Standard;
            // A new CLI process must not reuse IDs persisted by a prior process.
            // Core verifies noncollision with the stored IDs; never bypass its check.
            // Keep generated identities within JSON safe-integer range.
            std::random_device random;
            const auto candidate=(static_cast<std::uint64_t>(random())<<20 ^ random()) & ((1ULL<<51)-1);
            if(next_id<candidate+(1ULL<<32))next_id=candidate+(1ULL<<32);
            const auto tid=id();const auto first=id(animation::TimelineCheckpoint::max_cels);
            timeline=animation::TimelineCheckpoint::open(path(a[1]),tid,first,core::HistoryLimits{},c);
            d.reset();selection.reset();brush={};paint={};return "";
        }
        auto& t=anim();const auto rev=t.revision();
        if(op=="anim-save"){exact(a,2);animation::TimelineCheckpoint::save(t,path(a[1]));return "";}
        if(op=="anim-info"){exact(a,1);return timeline_info();}

        if(op=="anim-frame-pixel") {
            exact(a,4);const auto f=frame(a[1]);
            const auto x=integer(a[2],0,t.width()-1),y=integer(a[3],0,t.height()-1);
            return ",\"rgba16\":"+pixel_json(animation::frame_pixel(t,f,x,y));
        }
        if(op=="anim-frame-export") {
            exact(a,3);const auto f=frame(a[1]);
            if(f>=t.frame_count())invalid("frame outside timeline");
            write_bmp(t.width(),t.height(),path(a[2]),[&](int y,std::span<color::Rgba16> row) {
                animation::render_frame(t,f,{0,y,t.width(),y+1},row,row.size());
            });
            return "";
        }

        if(op=="anim-track-new") {
            exact(a,3);if(t.track_ids().size()>=1024)invalid("timeline track limit");
            animation::TrackRole role;
            if(a[2]=="background")role=animation::TrackRole::Background;
            else if(a[2]=="character")role=animation::TrackRole::Character;
            else if(a[2]=="effects")role=animation::TrackRole::Effects;
            else invalid("unknown track role");
            ready(t.add_track(rev,positive(a[1]),role));return "";
        }
        if(op=="anim-cel-new") {
            if(a.size()!=2&&a.size()!=3)invalid("anim-cel-new ID [standard|a4]");
            if(t.cel_ids().size()>=animation::TimelineCheckpoint::max_cels)invalid("timeline cel limit");
            const auto c=a.size()==3?capacity(a[2]):core::ColorCapacity::Standard;
            ready(t.create_cel(rev,positive(a[1]),core::HistoryLimits{},id(),c));return "";
        }
        if(op=="anim-expose"){exact(a,5);ready(t.expose(rev,positive(a[1]),{frame(a[2]),frame(a[3])},positive(a[4])));return "";}
        if(op=="anim-clear"){exact(a,3);ready(t.clear_exposure(rev,positive(a[1]),frame(a[2])));return "";}
        if(op=="anim-protect"){exact(a,3);ready(t.protect(rev,positive(a[1]),flag(a[2])));return "";}
        if(op=="anim-select") {
            exact(a,3);const auto target=t.target_at(positive(a[1]),frame(a[2]));
            if(!target)invalid("no exposed cel at requested track/frame");
            selection=*target;return "";
        }
        invalid("unknown animation command");
    }
    std::string run(const Args& a) {
        const auto& op=a[0];
        if(op=="expect"||op=="anim-expect") {
            const bool time=op=="anim-expect";
            const auto offset=time?9u:4u;
            if(a.size()<=offset||!guarded(a[offset]))invalid("expect requires a supported edit command");
            if(time) {
                const animation::CelTarget expected{positive(a[1]),nonnegative(a[2]),positive(a[3]),frame(a[4]),positive(a[5]),
                    {positive(a[6]),nonnegative(a[7]),positive(a[8])}};
                if(!timeline||current_cel()!=expected)throw std::runtime_error("stale timeline target");
            } else {
                const Target expected{positive(a[1]),nonnegative(a[2]),positive(a[3])};
                if(!d||timeline||d->target()!=expected)throw std::runtime_error("stale document target");
            }
            return run(Args(a.begin()+offset,a.end()));
        }
        if(op.starts_with("anim-"))return timeline_command(a);
        if(op=="new") {
            if(a.size()!=3&&a.size()!=4)invalid("new width height [standard|a4]");
            const int w=integer(a[1],1,32768),h=integer(a[2],1,32768);
            const auto c=a.size()==4?capacity(a[3]):core::ColorCapacity::Standard;
            d=std::make_unique<core::Document>(id(),w,h,core::HistoryLimits{},c);
            timeline.reset();selection.reset();brush={};paint={};return "";
        }
        if(op=="open") {
            if(a.size()!=2&&a.size()!=3)invalid("open path [standard|a4]");
            const auto c=a.size()==3?capacity(a[2]):core::ColorCapacity::Standard;
            d=core::checkpoint::open(path(a[1]),id(),core::HistoryLimits{},c);
            timeline.reset();selection.reset();brush={};paint={};return "";
        }
        if(op=="brush") {
            exact(a,11);
            Brush b{};core::BrushPaint p{};
            if(a[1]=="round")b.shape=TipShape::Round;
            else if(a[1]=="ink")b.shape=TipShape::Ink;
            else if(a[1]=="flat")b.shape=TipShape::Flat;
            else if(a[1]=="soft")b.shape=TipShape::Soft;
            else if(a[1]=="eraser")b.eraser=true;
            else invalid("unknown brush shape");
            b.radius=integer(a[2],1,Canvas::max_radius);
            b.grain=static_cast<std::uint8_t>(integer(a[3],0,100));
            color::Srgba8 c{};
            c.r=static_cast<std::uint8_t>(integer(a[4],0,255));
            c.g=static_cast<std::uint8_t>(integer(a[5],0,255));
            c.b=static_cast<std::uint8_t>(integer(a[6],0,255));
            c.a=static_cast<std::uint8_t>(integer(a[7],1,255));
            p.foreground=color::from_srgb8(c);
            p.width.enabled=flag(a[8]); p.width.pressure_opacity=flag(a[9]);
            p.width.density=static_cast<std::uint8_t>(integer(a[10],1,100));
            if(b.eraser && (b.grain || c.r || c.g || c.b || c.a!=255))invalid("eraser requires solid grain=0 and RGBA=0 0 0 255");
            brush=b;paint=p;return "";
        }

        if(op=="wet") {
            exact(a,3);
            const auto pickup=static_cast<std::uint16_t>(integer(a[1],0,65535));
            const auto deposit=static_cast<std::uint16_t>(integer(a[2],0,65535));
            if(pickup&&(brush.eraser||brush.shape!=TipShape::Round||brush.builds_up()))
                invalid("wet pickup requires a uniform round brush");
            paint.wet=pickup!=0;paint.pickup=pickup;paint.deposit=deposit;
            return "";
        }
        const auto& x=doc(); const auto target=x.target();
        if(op=="save") {
            if(timeline)invalid("use anim-save for a timeline");exact(a,2);core::checkpoint::save(x,path(a[1]),x.color_capacity());return "";
        }
        if(op=="export") {exact(a,2);bmp(x,path(a[1]));return "";}
        if(op=="export-psd"){exact(a,2);core::psd::export_psd(x,path(a[1]));return "";}
        if(op=="reference") {
            if(timeline)invalid("reference import on a timeline cel is not supported");
            if(a.size()!=4&&a.size()!=5)invalid("reference PATH X Y [top|above-paper]");
            auto position=core::LayerPosition::AbovePaper;
            if(a.size()==5) {
                if(a[4]=="top")position=core::LayerPosition::Top;
                else if(a[4]!="above-paper")invalid("unknown layer position");
            }
            const auto left=integer(a[2],0,x.layers().width()-1),top=integer(a[3],0,x.layers().height()-1);
            const auto r=core::reference_image::import_image(*d,path(a[1]),left,top,position);
            result(r);
            return ",\"committed\":"+boolean(r.committed)+
                (r.committed?",\"reference_layer\":"+std::to_string(x.layers().last_layer_id()):"");
        }
        if(op=="info") {
            exact(a,1);
            std::string s=",\"width\":"+std::to_string(x.layers().width())+
              ",\"height\":"+std::to_string(x.layers().height())+
              ",\"capacity\":"+json(x.color_capacity()==core::ColorCapacity::A4Dense?"a4":"standard")+
              ",\"layers\":[";
            for(std::size_t i=0;i<x.layers().layer_count();++i) {
                const auto l=x.layers().layer_at(i);
                if(i)s+=",";
                s+="{\"id\":"+std::to_string(l.id)+",\"visible\":"+boolean(l.visible)+
                   ",\"opacity\":"+std::to_string(l.opacity)+",\"locked\":"+boolean(i&&x.locked(l.id))+
                   ",\"name\":"+json(i?x.layers().name(l.id):std::string_view("Paper"),true)+"}";
            }
            return s+"]";
        }
        if(op=="layer-new"){exact(a,1);ready(timeline?timeline->create_layer(cel()):d->create_layer(target));return "";}
        if(op=="layer-select"){exact(a,2);const auto layer=positive(a[1]);ready(timeline?timeline->select_layer(cel(),layer):d->select_layer(target,layer));return "";}
        if(op=="layer-lock"){exact(a,2);const auto value=flag(a[1]);ready(timeline?timeline->lock_layer(cel(),value):d->set_locked(target,value));return "";}
        if(op=="layer-visible"){exact(a,2);const auto value=flag(a[1]);ready(timeline?timeline->set_visible(cel(),value):d->set_visible(target,value));return "";}
        if(op=="layer-name"){exact(a,2);ready(timeline?timeline->set_name(cel(),a[1]):d->set_name(target,a[1]));return "";}
        if(op=="layer-opacity"){exact(a,2);const auto value=integer(a[1],0,65535);ready(timeline?timeline->set_opacity(cel(),value):d->set_opacity(target,value));return "";}
        if(op=="undo"||op=="redo") {
            exact(a,1);const auto r=op=="undo"?(timeline?timeline->undo(cel()):d->undo(target)):(timeline?timeline->redo(cel()):d->redo(target));result(r);
            return ",\"committed\":"+boolean(r.committed);
        }
        if(op=="pixel") {
            exact(a,4);const auto px=integer(a[2],0,x.layers().width()-1),py=integer(a[3],0,x.layers().height()-1);
            return ",\"rgba16\":"+pixel_json(a[1]=="composite"?composite(x,px,py):x.layer_pixels(number<LayerId>(a[1],1,std::numeric_limits<LayerId>::max())).pixel(px,py));
        }

        if(op=="select-edit") {
            if(timeline)invalid("select-edit on timeline cel is not supported");
            if(a.size()!=9&&a.size()!=10)invalid("select-edit action transform L T R B DX DY [mask16-path]");
            core::SelectionRequest request{};
            request.target=target;
            if(a[1]=="move")request.action=core::SelectionAction::Move;
            else if(a[1]=="copy")request.action=core::SelectionAction::Copy;
            else if(a[1]=="erase")request.action=core::SelectionAction::Erase;
            else invalid("unknown selection action");
            if(a[2]=="identity")request.transform=core::SelectionTransform::Identity;
            else if(a[2]=="flip-x")request.transform=core::SelectionTransform::FlipHorizontal;
            else if(a[2]=="flip-y")request.transform=core::SelectionTransform::FlipVertical;
            else if(a[2]=="rot90")request.transform=core::SelectionTransform::Rotate90CW;
            else if(a[2]=="rot180")request.transform=core::SelectionTransform::Rotate180;
            else if(a[2]=="rot270")request.transform=core::SelectionTransform::Rotate270CW;
            else invalid("unknown selection transform");
            const int w=x.layers().width(),h=x.layers().height();
            request.region={integer(a[3],0,w-1),integer(a[4],0,h-1),integer(a[5],1,w),integer(a[6],1,h)};
            if(request.region.empty())invalid("empty selection region");
            const auto area=static_cast<std::uint64_t>(request.region.right-request.region.left)*
                static_cast<std::uint64_t>(request.region.bottom-request.region.top);
            if(area>2ULL*1024*1024)invalid("selection exceeds 2097152 pixels");
            request.dx=integer(a[7],-32768,32768);request.dy=integer(a[8],-32768,32768);
            if(request.action==core::SelectionAction::Erase&&
                (request.dx||request.dy||request.transform!=core::SelectionTransform::Identity))
                invalid("erase requires identity and zero offset");
            ready(x.check(target));
            std::vector<std::uint16_t> coverage;
            if(a.size()==10) {
                std::ifstream mask(path(a[9]),std::ios::binary);
                if(!mask)invalid("cannot open mask16 file");
                coverage.resize(static_cast<std::size_t>(area));
                for(auto& v:coverage) {
                    const int lo=mask.get(),hi=mask.get();
                    if(lo==EOF||hi==EOF)invalid("short or unreadable mask16 file");
                    v=static_cast<std::uint16_t>(lo|(hi<<8));
                }
                if(mask.get()!=EOF||mask.bad())invalid("mask16 must have exactly two bytes per pixel");
                request.coverage=coverage;
            }
            const auto r=d->apply_selection(request);result(r);
            return ",\"committed\":"+boolean(r.committed)+",\"damage\":["+
                std::to_string(r.damage.left)+","+std::to_string(r.damage.top)+","+
                std::to_string(r.damage.right)+","+std::to_string(r.damage.bottom)+"]";
        }
        if(op=="stroke") {
            if(a.size()<4||(a.size()-1)%3)invalid("stroke requires x y pressure triples");
            if((a.size()-1)/3>65536)invalid("too many points");
            std::vector<Sample> points;
            for(std::size_t i=1;i<a.size();i+=3) {
                points.push_back({integer(a[i],0,x.layers().width()-1),integer(a[i+1],0,x.layers().height()-1),
                    static_cast<std::uint16_t>(integer(a[i+2],0,65535)),true});
            }
            if(!points.front().pressure)invalid("first point pressure must be positive");
            ready(x.check(target));
            const auto ct=timeline?std::optional(cel()):std::nullopt;
            const auto ink=[&](InkEvent e,Brush b={},core::BrushPaint p={}) { return timeline?timeline->ink(*ct,e,b,p):d->ink(target,e,b,p); };
            try {
                Bounds damage;
                auto change=ink({Event::Begin,1,points.front()},brush,paint);
                result(change);damage.include(change.damage);
                for(std::size_t i=1;i<points.size();++i) {
                    change=ink({Event::Move,1,points[i]});
                    result(change);damage.include(change.damage);
                }
                const auto r=ink({Event::End,1,{}});
                result(r);damage.include(r.damage);return ",\"committed\":"+boolean(r.committed)+",\"damage\":["+
                    std::to_string(damage.left)+","+std::to_string(damage.top)+","+
                    std::to_string(damage.right)+","+std::to_string(damage.bottom)+"]";
            }catch(...) {
                if(x.drawing())(void)ink({Event::Cancel,1,{}});
                throw;
            }
        }
        invalid("unknown command");
    }
};
enum class Line { End, Ok, TooLong, Bad };
Line read_line(std::istream& in,std::string& out) {
    out.clear();bool too_long=false;char c;
    while(in.get(c)) {
        if(c=='\n')return too_long?Line::TooLong:Line::Ok;
        if(out.size()<max_line)out+=c;
        else too_long=true;
    }
    if(in.bad()||(!in.eof()&&in.fail()))return Line::Bad;
    if(too_long)return Line::TooLong;
    return out.empty()?Line::End:Line::Ok;
}
int process(std::istream& in) {
    Session s;std::string l;std::uint64_t n=0;bool failed=false;
    while(true) {
        const auto status=read_line(in,l);
        if(status==Line::End)break;
        ++n;
        try {
            if(status==Line::Bad)throw std::runtime_error("input read failed");
            if(status==Line::TooLong)invalid("line too long");
            if(n==1&&l.starts_with("\xEF\xBB\xBF"))l.erase(0,3);
            auto a=tokenize(l);
            if(a.empty())continue;
            const auto extra=s.run(a);
            std::cout<<"{\"ok\":true,\"line\":"<<n<<",\"command\":"<<json(a[0])<<s.state()<<extra<<"}\n";
        }catch(const std::exception& e) {
            failed=true;
            std::cout<<"{\"ok\":false,\"line\":"<<n<<",\"error\":"<<json(e.what())<<s.state()<<"}\n";
        }
        std::cout.flush();
        if(!std::cout||status==Line::Bad)return 2;
    }
    return failed?1:0;
}
int entry(const std::vector<fs::path>& a) {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
#endif
    if(a.size()==1)return process(std::cin);
    if(a.size()==2&&a[1]==L"--version"){std::cout<<"slopigment2 CLI 0.4.1 (SLCR v1, SLAN v1, PSD export, reference import)\n";return 0;}
    if(a.size()==2&&a[1]==L"--help"){
        std::cout<<"slopigment2 [--script PATH | --version | --help]\n"
          "UTF-8 commands on stdin; JSON lines on stdout.\n"
          "new W H [standard|a4]; open PATH [standard|a4]; save PATH; export PATH.bmp; export-psd PATH.psd; info\n"
          "reference PATH X Y [top|above-paper] (hidden, locked reference layer)\n"
          "layer-new; layer-select ID; layer-lock 0|1; layer-visible 0|1; layer-opacity 0..65535; layer-name TEXT\n"
          "brush SHAPE RADIUS GRAIN R G B A WIDTH_PRESSURE OPACITY_PRESSURE DENSITY\n"
          "stroke X Y PRESSURE [X Y PRESSURE ...]; undo; redo; pixel ID|composite X Y\n"
          "wet PICKUP DEPOSIT; select-edit ACTION TRANSFORM L T R B DX DY [MASK16_PATH]\n"
          "anim-new W H FRAMES FPS_NUM FPS_DEN; anim-open PATH; anim-save PATH; anim-info\n"
          "anim-track-new ID ROLE; anim-cel-new ID [standard|a4]; anim-expose TRACK BEGIN END CEL\n"
          "anim-clear TRACK BEGIN; anim-select TRACK FRAME; anim-protect CEL 0|1\n"
          "anim-frame-pixel FRAME X Y; anim-frame-export FRAME PATH.bmp\n"
          "expect DOC REV LAYER COMMAND...; anim-expect TL LAYOUT TRACK FRAME CEL DOC REV LAYER COMMAND...\n";
        return 0;
    }
    if(a.size()==3&&a[1]==L"--script") {
        std::ifstream f(a[2],std::ios::binary);
        if(!f){std::cerr<<"cannot open script\n";return 2;}
        return process(f);
    }
    std::cerr<<"invalid arguments; use --help\n";return 2;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
#else
int main(int argc,char** argv) {
#endif
    try {
        std::vector<fs::path> a;for(int i=0;i<argc;++i)a.emplace_back(argv[i]);
        return entry(a);
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 2;}
}

