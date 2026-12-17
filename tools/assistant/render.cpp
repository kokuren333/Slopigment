// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/gui/action_contract.hpp"
#ifdef SLOPIGMENT_COLORPROJECT
#include "product/generation/colorproject/view.hpp"
#include "product/generation/layerio/layers.hpp"
#endif
#include <array>
#include <algorithm>
#include <span>

namespace assistant {
namespace {
using Gray = std::vector<std::uint16_t>;

int width(Bounds b) { return b.right-b.left; }
int height(Bounds b) { return b.bottom-b.top; }
Gray composite(const api::Session& session, Bounds b, api::RequestId preview = 0) {
    Gray pixels(width(b)*height(b));
    const auto done = session.render({b,pixels,static_cast<std::size_t>(width(b))},b,b,preview);
    if (done.left != b.left || done.top != b.top || done.right != b.right || done.bottom != b.bottom)
        throw std::logic_error("incomplete composite");
    return pixels;
}
Json raster(Bounds b, const Gray& pixels) {
    Array values;
    values.reserve(pixels.size());
    for (auto pixel : pixels) values.emplace_back(pixel);
    return Object{{"region",serialize(b)},{"width",width(b)},{"height",height(b)},
                  {"gray16",std::move(values)}};
}

#ifdef SLOPIGMENT_COLORPROJECT
namespace studio = slopigment::studio;
Json rgba(Bounds b, auto sample) {
    Array values;
    values.reserve(4*width(b)*height(b));
    for (int y=b.top; y<b.bottom; ++y) for (int x=b.left; x<b.right; ++x) {
        const auto p = sample(x,y);
        for (auto component : {p.r,p.g,p.b,p.a}) values.emplace_back(component);
    }
    return Object{{"region",serialize(b)},{"width",width(b)},{"height",height(b)},{"rgba16",std::move(values)}};
}

Json color_png(const core::Document& doc, Bounds b) {
    namespace gui = studio::gui;
    // Export the same transparent composite as Studio. Crop before encoding.
    auto image = gui::layerio::capture(doc,gui::layerio::Output::Png).flatten();
    if (image.width!=width(b) || image.height!=height(b)) {
        std::size_t dest = 0;
        for (int y=b.top; y<b.bottom; ++y)
            for (int x=b.left; x<b.right; ++x)
                image.pixels[dest++] = image.pixels[std::size_t(y)*image.width+x];
        image.width = width(b);
        image.height = height(b);
        image.pixels.resize(dest);
    }
    const auto bytes = gui::encode_linear_rgba_png(image);
    const string_view data(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    return Object{{"mimeType","image/png"},{"encoding","base64"},{"width",image.width},
                  {"height",image.height},{"data",base64(data)}};
}
#endif

void be32(string& dest, std::uint32_t n) {
    for (int shift : {24,16,8,0}) dest += static_cast<char>(n >> shift);
}
std::uint32_t crc32(string_view bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t,256> t{};
        for (unsigned i = 0; i < 256; ++i) {
            std::uint32_t v = i;
            for (int bit = 0; bit < 8; ++bit) v = (v>>1) ^ ((v&1) ? 0xedb88320u : 0u);
            t[i] = v;
        }
        return t;
    }();
    std::uint32_t crc = 0xffffffff;
    for (unsigned char byte : bytes) crc = table[(crc ^ byte) & 255] ^ (crc >> 8);
    return ~crc;
}
void chunk(string& dest, string_view type, string_view payload) {
    be32(dest,static_cast<std::uint32_t>(payload.size()));
    const auto begin = dest.size();
    dest += type;
    dest += payload;
    be32(dest,crc32(string_view(dest).substr(begin)));
}

// Grayscale, 8 bits, filter None. Stored DEFLATE blocks keep both runtime
// and maximum reply size predictable, including a completely noisy sheet.
string png(const Gray& gray, int w, int h) {
    string file = "\x89PNG\r\n\x1a\n";
    string header;
    be32(header,w);
    be32(header,h);
    header += '\x08';
    header.append(4,'\0');
    chunk(file,"IHDR",header);

    string rows;
    rows.reserve((w+1)*h);
    std::size_t index = 0;
    for (int y = 0; y < h; ++y) {
        rows += '\0';
        for (int x = 0; x < w; ++x)
            rows += static_cast<char>((gray[index++] + 128u) / 257u);
    }
    string z = "\x78\x01";
    for (std::size_t start = 0; start < rows.size();) {
        const auto count = std::min<std::size_t>(65535,rows.size()-start);
        z += start + count == rows.size() ? '\x01' : '\0';
        for (auto length : {count,65535-count}) {
            z += static_cast<char>(length);
            z += static_cast<char>(length >> 8);
        }
        z.append(rows,start,count);
        start += count;
    }
    std::uint32_t low = 1, high = 0;
    for (unsigned char v : rows) {
        low = (low + v) % 65521;
        high = (high + low) % 65521;
    }
    be32(z,(high<<16)|low);
    chunk(file,"IDAT",z);
    chunk(file,"IEND",{});
    return file;
}
} // namespace

string base64(string_view bytes) {
    constexpr string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    string out;
    out.reserve((bytes.size()+2)/3*4);
    auto at = [&](std::size_t i) -> unsigned {
        return i < bytes.size() ? static_cast<unsigned char>(bytes[i]) : 0u;
    };
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto n = (at(i)<<16)|(at(i+1)<<8)|at(i+2);
        out += alphabet[n>>18];
        out += alphabet[(n>>12)&63];
        out += i+1 < bytes.size() ? alphabet[(n>>6)&63] : '=';
        out += i+2 < bytes.size() ? alphabet[n&63] : '=';
    }
    return out;
}

Json Engine::preview_pixels(Bounds b, api::RequestId id) const {
#ifdef SLOPIGMENT_COLORPROJECT
    if (layers().has_color()) {
        const auto* overlay = session->preview_ink(id);
        return rgba(b,[&](int x, int y) { return studio::colorproject::display(doc(),x,y,overlay); });
    }
#endif
    return raster(b,composite(*session,b,id));
}
Json Engine::render(const Json& a) {
    return preview_pixels(read_region(a,layers().width(),layers().height(),max_render));
}
Json Engine::export_png(const Json& a) {
    if (doc().drawing()) require_ready(Verdict::Busy);
#ifdef SLOPIGMENT_COLORPROJECT
    // Keep Base64 and both MCP representations inside the reply limit even
    // for uncompressed 16-bit RGBA rows. Larger regions can be tiled.
    if (layers().has_color())
        return color_png(doc(),read_region(a,layers().width(),layers().height(),524288));
#endif
    const auto b = read_region(a,layers().width(),layers().height(),max_pixels);
    const auto bytes = png(composite(*session,b),width(b),height(b));
    return Object{{"mimeType","image/png"},{"encoding","base64"},{"width",width(b)},
                  {"height",height(b)},{"data",base64(bytes)}};
}
Json Engine::view_render(const Json& a) {
    using namespace slopigment::studio::rendering;
    const int w = a.at("width").as_int(), h = a.at("height").as_int();
    const Bounds area{0,0,w,h};
    const Viewport viewport(zoom/100.0,96,{double(pan_x),double(pan_y)});
#ifdef SLOPIGMENT_COLORPROJECT
    if (layers().has_color()) {
        return rgba(area,[&](int x, int y) {
            const auto p = viewport.pixel_at({x+0.5,y+0.5},layers());
            return p ? studio::generation::composite(doc(),p->x,p->y)
                     : studio::color::Rgba16{49151,49151,49151,65535};
        });
    }
#endif
    Gray pixels(w*h);
    ViewportRenderer renderer(layers(),{area,pixels,static_cast<std::size_t>(w)},49151);
    (void)renderer.update(viewport,{},area);
    return raster(area,pixels);
}

Json Engine::workspace_render(const Json& a) {
    const auto v = workspace().layout().viewport;
    if (v.width*v.height > max_pixels)
        fail("work_limit","画面全体が描画用メモリの上限を超えます。","viewport",
             "workspace.resize で画面を 4,194,304 画素以下にしてください。");
    const auto b = read_region(a,v.width,v.height,max_render);
    std::vector<std::uint32_t> surface(v.width*v.height);
    if (!slopigment::studio::gui::desktop_snapshot(workspace(),doc()).render(surface,ui::Paper::White))
        throw std::logic_error("workspace render failed");
    Array rgb;
    rgb.reserve(width(b)*height(b));
    for (int y = b.top; y < b.bottom; ++y)
        for (int x = b.left; x < b.right; ++x)
            rgb.emplace_back(surface[y*v.width+x]);
    return Object{{"region",serialize(b)},{"width",width(b)},{"height",height(b)},{"rgb24",std::move(rgb)}};
}
} // namespace assistant
