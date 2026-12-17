// SPDX-License-Identifier: Apache-2.0
#include "product/gui/png.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace slopigment::studio::gui {
namespace {
using Bytes = std::vector<std::uint8_t>;
using Data = std::span<const std::uint8_t>;
constexpr std::array<std::uint8_t,8> signature{137,80,78,71,13,10,26,10};

void require(bool valid) {
    if (!valid) throw std::invalid_argument("invalid or unsupported PNG");
}
std::size_t area(unsigned w,unsigned h) {
    require(w && h && w <= 32768 && h <= 32768 && w <= png_pixel_limit/h);
    return std::size_t(w)*h;
}
void put(Bytes& out, std::uint32_t n) {
    for (int shift : {24,16,8,0}) out.push_back(std::uint8_t(n >> shift));
}
Data take(Data& in, std::size_t n) {
    require(n <= in.size());
    const auto part = in.first(n);
    in = in.subspan(n);
    return part;
}
std::uint32_t get(Data& in) {
    std::uint32_t n = 0;
    for (auto b : take(in,4)) n = n*256+b;
    return n;
}
std::uint32_t crc(Data data) {
    static constexpr auto table = [] {
        std::array<std::uint32_t,256> t{};
        for (unsigned i=0;i<t.size();++i) {
            auto v = i;
            for (int j=0;j<8;++j) v = (v>>1) ^ ((v&1) ? 0xedb88320u : 0);
            t[i] = v;
        }
        return t;
    }();
    std::uint32_t n = 0xffffffff;
    for (auto b : data) n = table[(n^b)&255] ^ (n>>8);
    return ~n;
}
std::uint32_t adler(Data data) {
    std::uint32_t a=1,b=0;
    while (!data.empty()) {
        for (auto v : take(data,std::min<std::size_t>(4096,data.size()))) {
            a += v;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b<<16)|a;
}
void chunk(Bytes& out,std::string_view type,Data body) {
    put(out,std::uint32_t(body.size()));
    const auto start = out.size();
    out.insert(out.end(),type.begin(),type.end());
    out.insert(out.end(),body.begin(),body.end());
    put(out,crc(Data(out).subspan(start)));
}

// RFC 1951 fields are packed low bit first. Huffman symbols alone are read
// from the high end of their code, one bit at a time.
struct Bits {
    Data in;
    unsigned offset{};
    unsigned get(unsigned n) {
        unsigned v = 0;
        for (unsigned i=0; i<n; ++i) {
            require(!in.empty());
            v |= ((in[0]>>offset)&1u)<<i;
            if (++offset == 8) align();
        }
        return v;
    }
    void align() {
        if (offset) in = in.subspan(1);
        offset = 0;
    }
};

struct Codes {
    std::array<unsigned,16> counts{};
    std::array<unsigned,288> order{};
    explicit Codes(Data sizes, bool require_full = false) {
        require(sizes.size() <= order.size());
        for (auto n : sizes) {
            require(n <= 15);
            if (n) ++counts[n];
        }
        unsigned available = 1, symbols = 0;
        auto start = counts;
        for (unsigned n=1; n<=15; ++n) {
            available *= 2;
            require(counts[n] <= available);
            available -= counts[n];
            start[n] = symbols;
            symbols += counts[n];
        }
        require(!available || (!require_full && symbols == counts[1] && symbols <= 1));
        for (unsigned i=0; i<sizes.size(); ++i)
            if (sizes[i]) order[start[sizes[i]]++] = i;
    }
    unsigned read(Bits& input) const {
        unsigned first=0, index=0, code=0;
        for (unsigned n=1; n<=15; ++n) {
            code = 2*code+input.get(1);
            if (code < first+counts[n]) return order[index+code-first];
            index += counts[n];
            first = 2*(first+counts[n]);
        }
        throw std::invalid_argument("invalid PNG code");
    }
};

void compressed(Bits& bits, Bytes& rows, std::size_t size, unsigned window, bool fixed) {
    std::array<std::uint8_t,320> lengths{};
    unsigned literals=288, distances=32;
    if (fixed) {
        for (unsigned i=0; i<288; ++i) lengths[i] = i<144 ? 8 : i<256 ? 9 : i<280 ? 7 : 8;
        std::fill_n(lengths.begin()+288,32,5);
    } else {
        literals = 257+bits.get(5);
        distances = 1+bits.get(5);
        require(literals<=286);
        const auto n = 4+bits.get(4);
        constexpr unsigned permutation[]{16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        std::array<std::uint8_t,19> sizes{};
        for (unsigned i=0; i<n; ++i) sizes[permutation[i]] = std::uint8_t(bits.get(3));
        const Codes codes(sizes,true);
        for (unsigned i=0; i<literals+distances;) {
            const unsigned c = codes.read(bits);
            if (c<16) lengths[i++] = std::uint8_t(c);
            else {
                require(c!=16 || i);
                const auto repeat = c==16 ? 3+bits.get(2) : c==17 ? 3+bits.get(3) : 11+bits.get(7);
                require(repeat <= literals+distances-i);
                const auto length = c==16 ? lengths[i-1] : 0;
                std::fill_n(lengths.begin()+i,repeat,length);
                i += repeat;
            }
        }
    }
    require(lengths[256]!=0);
    const Codes literal(Data(lengths).first(literals)), distance(Data(lengths).subspan(literals,distances));
    for (;;) {
        const unsigned c = literal.read(bits);
        if (c==256) return;
        require(c<=285 && rows.size()<size);
        if (c<256) { rows.push_back(std::uint8_t(c)); continue; }
        const unsigned extra = c<265 ? 0 : (c-261)/4;
        const unsigned length = c<=264 ? c-254 : c==285 ? 258 :
            3+((4+(c-265)%4)<<extra)+bits.get(extra);
        const unsigned d = distance.read(bits);
        require(d<=29);
        const unsigned shift = d<4 ? 0 : d/2-1;
        const unsigned back = d<4 ? d+1 : 1+((2+d%2)<<shift)+bits.get(shift);
        require(length<=size-rows.size() && back<=rows.size() && back<=window);
        for (unsigned i=0; i<length; ++i) rows.push_back(rows[rows.size()-back]);
    }
}

Bytes inflate(Data stream, std::size_t size) {
    const auto z = take(stream,2);
    require((z[0]&15)==8 && z[0]<=0x78 && !(z[1]&32) && (256*z[0]+z[1])%31==0);
    const auto window = 256u<<(z[0]>>4);
    Bytes rows;
    rows.reserve(size);
    Bits bits{stream};
    bool last{};
    unsigned blocks{};
    do {
        require(++blocks<=65536);
        last = bits.get(1)!=0;
        const auto kind = bits.get(2);
        require(kind!=3);
        if (kind) compressed(bits,rows,size,window,kind==1);
        else {
            bits.align();
            const auto n = bits.get(16);
            require((n^bits.get(16))==65535 && n<=size-rows.size());
            const auto block = take(bits.in,n);
            rows.insert(rows.end(),block.begin(),block.end());
        }
    } while (!last);
    bits.align();
    require(rows.size()==size && get(bits.in)==adler(rows) && bits.in.empty());
    return rows;
}

int predict(unsigned filter, int left, int above, int corner) {
    if (!filter) return 0;
    if (filter==1) return left;
    if (filter==2) return above;
    if (filter==3) return (left+above)/2;
    const int a = std::abs(above-corner), b = std::abs(left-corner);
    const int c = std::abs(left+above-2*corner);
    return a<=b && a<=c ? left : b<=c ? above : corner;
}

// White point, red, green and blue xy pairs in PNG's 1/100000 units.
const Bytes& primaries() {
    static const auto values = [] {
        Bytes bytes;
        for (auto n : {31270u,32900u,64000u,33000u,30000u,60000u,15000u,6000u})
            put(bytes,n);
        return bytes;
    }();
    return values;
}

void sample16(Bytes& rows, std::uint16_t v) {
    rows.push_back(std::uint8_t(v >> 8));
    rows.push_back(std::uint8_t(v));
}

// A single IDAT with stored DEFLATE blocks. Write it directly into the
// result to avoid a second full-size copy of the filtered scanlines.
Bytes encode_rows(unsigned w, unsigned h, std::uint8_t depth, std::uint8_t type, Data rows) {
    Bytes out(signature.begin(),signature.end()), header;
    put(header,w);
    put(header,h);
    header.insert(header.end(),{depth,type,0,0,0});
    chunk(out,"IHDR",header);
    if (type == 6) {
        if (depth == 8) chunk(out,"sRGB",std::array<std::uint8_t,1>{0});
        else {
            Bytes gamma;
            put(gamma,100000); // linear, never tag these samples as nonlinear sRGB
            chunk(out,"gAMA",gamma);
            chunk(out,"cHRM",primaries());
        }
    }
    const auto packed = rows.size() + 5*((rows.size()+65534)/65535) + 6;
    const auto total = out.size()+12+packed+12;
    if (total > png_byte_limit) throw std::length_error("PNG exceeds 64 MiB output limit");
    out.reserve(total);
    put(out,std::uint32_t(packed));
    const auto start = out.size();
    out.insert(out.end(),{'I','D','A','T',0x78,0x01});
    auto remaining = rows;
    while (!remaining.empty()) {
        const auto block = take(remaining,std::min<std::size_t>(65535,remaining.size()));
        out.push_back(remaining.empty() ? 1 : 0);
        for (auto n : {block.size(),65535-block.size()}) {
            out.push_back(std::uint8_t(n));
            out.push_back(std::uint8_t(n>>8));
        }
        out.insert(out.end(),block.begin(),block.end());
    }
    put(out,adler(rows));
    put(out,crc(Data(out).subspan(start)));
    chunk(out,"IEND",{});
    return out;
}
} // namespace

Bytes encode_png(std::span<const std::uint16_t> gray,int width,int height) {
    require(width>0 && height>0);
    const auto w = unsigned(width), h = unsigned(height);
    require(area(w,h)==gray.size());
    Bytes rows;
    rows.reserve(gray.size()*2+h);
    for (unsigned y=0;y<h;++y) {
        rows.push_back(0); // None
        for (auto sample : gray.subspan(std::size_t(y)*w,w)) sample16(rows,sample);
    }
    return encode_rows(w,h,16,0,rows);
}

Bytes encode_rgba_png(Data rgba, int width, int height) {
    require(width>0 && height>0);
    const auto w = unsigned(width), h = unsigned(height);
    require(rgba.size()==area(w,h)*4);
    Bytes rows;
    rows.reserve(rgba.size()+h);
    while (!rgba.empty()) {
        rows.push_back(0);
        const auto row = take(rgba,w*4);
        rows.insert(rows.end(),row.begin(),row.end());
    }
    return encode_rows(w,h,8,6,rows);
}

#ifdef SLOPIGMENT_LAYERIO
namespace {
Bytes encode_linear16(unsigned w, unsigned h, std::span<const color::Rgba16> pixels) {
    const auto size = pixels.size()*8+h;
    if (size > png_byte_limit) throw std::length_error("16-bit PNG exceeds 64 MiB");
    Bytes rows;
    rows.reserve(size);
    for (std::size_t i=0; i<pixels.size(); ++i) {
        const auto p = pixels[i];
        if (i%w == 0) rows.push_back(0);
        for (auto c : {p.r,p.g,p.b}) {
            require(c<=p.a);
            // Rounding back after multiplying by a/65535 is exact since
            // the unassociated step cannot be larger than one.
            sample16(rows,p.a ? std::uint16_t((65535u*c+p.a/2u)/p.a) : 0);
        }
        sample16(rows,p.a);
    }
    return encode_rows(w,h,16,6,rows);
}
} // namespace

Bytes encode_linear_rgba_png(const LinearRgbaImage& image) {
    require(image.width>0 && image.height>0);
    const auto w = unsigned(image.width), h = unsigned(image.height);
    const auto count = area(w,h);
    require(image.pixels.size()==count);
    Bytes rows;
    rows.reserve(count*4+h);
    for (std::size_t i=0; i<count; ++i) {
        const auto p = image.pixels[i];
        const auto s = color::to_srgb8(p);
        if (color::from_srgb8(s) != p) {
            // A pressure edge, blend or very small alpha may have no exact
            // RGBA8 encoding. Never erase it by rounding it to the nearest byte.
            Bytes{}.swap(rows);
            return encode_linear16(w,h,image.pixels);
        }
        if (i%w == 0) rows.push_back(0);
        rows.insert(rows.end(),{s.r,s.g,s.b,s.a});
    }
    return encode_rows(w,h,8,6,rows);
}
#endif

static GrayImage decode_png_pixels(Data file, RgbaImage* rgba, LinearRgbaImage* working = nullptr) {
    require(file.size()<=png_byte_limit && std::ranges::equal(take(file,8),signature));
    const auto chunk = [&](std::string_view& type) {
        const auto n = get(file);
        require(n<=png_byte_limit);
        const auto contents = take(file,std::size_t(n)+4);
        require(get(file)==crc(contents));
        type = {reinterpret_cast<const char*>(contents.data()),4};
        return contents.subspan(4);
    };
    std::string_view type;
    auto meta = chunk(type);
    require(type=="IHDR" && meta.size()==13);
    const auto w = get(meta), h = get(meta);
    const auto count = area(w,h);
    require((meta[0]==8 || meta[0]==16) && !meta[2] && !meta[3] && !meta[4]);
    require(meta[1]==0 || meta[1]==2 || meta[1]==4 || meta[1]==6);
    const bool rgb = meta[1]&2, alpha = meta[1]&4;
    const unsigned stride = (meta[0]/8)*((rgb ? 3u : 1u)+(alpha ? 1u : 0u));
    const auto row = std::size_t(w)*stride+1;
    require(row*h<=png_byte_limit);
    Bytes stream;
    bool have_data = false, finished = false;
    bool srgb = false, gamma = false, linear = false, chroma = false, standard = false;
    unsigned chunks{};
    for (;;) {
        require(++chunks<=65536);
        const auto body = chunk(type);
        if (type=="IEND") {
            require(body.empty() && file.empty() && have_data);
            break;
        }
        if (type=="IDAT") {
            require(!finished);
            stream.insert(stream.end(),body.begin(),body.end());
            have_data = true;
        } else {
            // Read only pixel samples. Reject transparency keys, animation,
            // palette and unhandled colour profiles rather than losing data.
            if (type=="sRGB") {
                require(!have_data && !srgb && body.size()==1 && body[0]<=3);
                srgb = true;
            } else if (type=="gAMA") {
                require(!have_data && !gamma && body.size()==4);
                gamma = true;
                auto value = body;
                linear = get(value)==100000;
            } else if (type=="cHRM") {
                require(!have_data && !chroma && body.size()==32);
                chroma = true;
                standard = std::ranges::equal(body,primaries());
            } else require((type=="pHYs" && body.size()==9) ||
                           type=="tEXt" || type=="iTXt" || type=="tIME");
            finished = have_data;
        }
    }
    require(!linear || (!srgb && (!chroma || standard)));
    if (working) require(meta[1]==6 && ((meta[0]==8 && srgb && !gamma && !chroma) ||
                                      (meta[0]==16 && linear && standard)));
    auto rows = inflate(stream,row*h);
    GrayImage image{int(w),int(h),{}};
    if (rgba) {
        rgba->width = int(w);
        rgba->height = int(h);
        rgba->rgba.reserve(count*4);
    } else if (working) {
        working->width = int(w);
        working->height = int(h);
        working->pixels.reserve(count);
    } else image.gray.reserve(count);
    for (unsigned y=0;y<h;++y) {
        const auto begin = y*row;
        const auto filter = rows[begin];
        require(filter<=4);
        if (filter) for (std::size_t i=begin+1; i<begin+row; ++i) {
            const bool left = i>begin+stride;
            rows[i] = std::uint8_t(rows[i]+predict(filter,left ? rows[i-stride] : 0,
                                                   y ? rows[i-row] : 0,
                                                   left && y ? rows[i-row-stride] : 0));
        }
        auto i = begin+1;
        const auto sample = [&] {
            const auto high = rows[i++];
            return std::uint16_t(high*256+(meta[0]==16 ? rows[i++] : high));
        };
        for (unsigned x=0;x<w;++x) {
            const auto r = sample();
            const auto g = rgb ? sample() : r;
            const auto b = rgb ? sample() : r;
            const auto a = alpha ? sample() : std::uint16_t{65535};
            if (rgba || working) {
#ifdef SLOPIGMENT_LAYERIO
                if (linear) {
                    const auto mul = [a](std::uint32_t c) { return std::uint16_t((a*c+32767u)/65535u); };
                    const color::Rgba16 p{mul(r),mul(g),mul(b),a};
                    if (working) working->pixels.push_back(p);
                    else {
                        const auto s = color::to_srgb8(p);
                        rgba->rgba.insert(rgba->rgba.end(),{s.r,s.g,s.b,s.a});
                    }
                    continue;
                }
                if (working) {
                    working->pixels.push_back(color::from_srgb8({std::uint8_t(r>>8),std::uint8_t(g>>8),
                                                                std::uint8_t(b>>8),std::uint8_t(a>>8)}));
                    continue;
                }
#endif
                require(rgba && !linear);
                for (auto c : {r,g,b,a})
                    rgba->rgba.push_back(static_cast<std::uint8_t>((unsigned(c)+128u)/257u));
            } else {
                if (r!=g || r!=b || a!=65535) throw RequiresRgba();
                image.gray.push_back(r);
            }
        }
    }
    return image;
}
GrayImage read_png(Data file) { return decode_png_pixels(file,nullptr); }
RgbaImage read_rgba_png(Data file) {
    RgbaImage out;
    decode_png_pixels(file,&out);
    return out;
}
#ifdef SLOPIGMENT_LAYERIO
LinearRgbaImage read_linear_rgba_png(Data file) {
    LinearRgbaImage out;
    decode_png_pixels(file,nullptr,&out);
    return out;
}
#endif
} // namespace slopigment::studio::gui
