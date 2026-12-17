// SPDX-License-Identifier: Apache-2.0
#include "product/generation/layerio/layers.hpp"
#include "product/generation/api.hpp"
#include <algorithm>
#include <limits>
#include <utility>

namespace slopigment::studio::gui {
namespace layerio {
namespace {
constexpr int side = core::LayerPixels::side;
std::u8string digits(std::uint64_t value) {
    const auto number = std::to_string(value);
    return {number.begin(),number.end()};
}
std::u8string layer_label(LayerId id) {
    return u8"Layer " + digits(id);
}

void check_png(const core::Document& doc) {
    if (doc.drawing()) throw ExportError(u8"ペンを離してから PNG を保存してください");
    if (std::size_t(doc.layers().width()) > png_pixel_limit/std::size_t(doc.layers().height()))
        throw std::length_error("PNG exceeds 16777216 pixels");
}

int byte_opacity(LayerInfo info) { return (info.opacity+128)/257; }

std::u8string psd_name(const core::Document& doc, LayerInfo info) {
    if (info.id > std::numeric_limits<std::uint32_t>::max())
        throw ExportError(layer_label(info.id)+u8" の ID は PSD の 32 ビットを超えます");
    if (doc.locked(info.id))
        throw ExportError(layer_label(info.id)+u8" のロックは PSD に保存できません。解除して再試行してください");
    if (info.opacity && !byte_opacity(info))
        throw ExportError(layer_label(info.id)+u8" の不透明度は PSD の 8 ビットで 0 になります");
    const auto name = doc.layers().name(info.id);
    if (name.empty()) return layer_label(info.id);
    // LayerModel already checked UTF-8. Do not truncate or replace a long
    // artist-supplied name with a generated label.
    unsigned units = 0;
    for (const unsigned char c : name) {
        if ((c & 0xc0) != 0x80) units += c>=0xf0 ? 2u : 1u;
        if (units>255)
            throw ExportError(layer_label(info.id)+u8" の層名が PSD の上限（UTF-16 で 255 単位）を超えます");
    }
    return {name.begin(),name.end()};
}

template<class Apply>
void consume(Plane& plane, int width, int height, Apply apply) {
    if (plane.ink) {
        plane.ink->visit_tiles([&](int col, int row, const Canvas::Tile& alpha) {
            const int x=col*side, y=row*side;
            const int w=std::min(side,width-x), h=std::min(side,height-y);
            for (int j=0; j<h; ++j) {
                auto dst = std::size_t(y+j)*width+x;
                for (int i=0; i<w; ++i,++dst) {
                    const auto a = alpha[std::size_t(j*side+i)];
                    if (a) apply(dst,color::Rgba16{0,0,0,a});
                }
            }
        });
        plane.ink.reset();
        return;
    }
    for (const auto& tile : plane.tiles) {
        auto src = tile.pixels.begin();
        for (int row=0; row<tile.height; ++row) {
            auto dst = std::size_t(tile.y+row)*width+tile.x;
            for (int i=0; i<tile.width; ++i,++src,++dst)
                if (src->a) apply(dst,*src);
        }
    }
    plane.tiles.clear();
}
} // namespace

Frozen capture(const core::Document& doc, Output output) {
    const auto& stack = doc.layers();
    const auto count = stack.layer_count()-1;
    Frozen frozen{stack.width(),stack.height(),generation::has_color(doc),output,{}};
    if (output==Output::Psd) {
        if (doc.drawing()) throw ExportError(u8"ペンを離してから PSD を書き出してください");
        if (frozen.width>30000 || frozen.height>30000)
            throw ExportError(u8"PSD の幅と高さは 30,000 px 以下にしてください");
        if (count>psd_layer_limit(frozen.width,frozen.height))
            throw std::length_error("PSD layer count or decoded size exceeds limit");
        if (doc.dpi()) throw ExportError(u8"この PSD 出力では原稿の解像度指定を保持できません");
        frozen.layers.reserve(count);
    } else check_png(doc);

    // Bound detached tile payload separately from the encoded file budget.
    auto remaining = psd::default_byte_limit;
    for (std::size_t index=1; index<=count; ++index) {
        const auto info = stack.layer_at(index);
        if (output==Output::Png && (!info.visible || !info.opacity)) continue;
        auto& plane = frozen.layers.emplace_back();
        plane.info = info;
        if (output==Output::Psd) plane.name = psd_name(doc,info);
        const auto view = core::LayerPixels::at(stack,index);
        if (!view.is_color()) {
            // Only unpromoted ink can use the compact, alpha-only copy.
            // A promoted layer may still have ink underneath its color tiles.
            const auto& ink = stack.canvas(info.id);
            if (ink.tile_count()>remaining/Canvas::tile_bytes())
                throw std::length_error("export ink tile budget exceeded");
            remaining-=ink.tile_count()*Canvas::tile_bytes();
            plane.ink.emplace(ink);
            continue;
        }
        view.visit_tiles(
            [&](int col, int row, const core::LayerPixels::Tile& pixels) {
                const int x=col*side, y=row*side;
                const int w=std::min(side,frozen.width-x), h=std::min(side,frozen.height-y);
                const auto n = std::size_t(w)*h;
                if (n>remaining/sizeof(color::Rgba16))
                    throw std::length_error("export color tile budget exceeded");
                remaining-=n*sizeof(color::Rgba16);
                auto& tile = plane.tiles.emplace_back(Tile{x,y,w,h,{}});
                // A full tile is already the exact layer_pixel representation.
                // Sample partial tiles in document space, dropping all padding.
                if (w==side && h==side) tile.pixels.assign(pixels.begin(),pixels.end());
                else {
                    tile.pixels.reserve(n);
                    for (int j=y; j<y+h; ++j)
                        for (int i=x; i<x+w; ++i)
                            tile.pixels.push_back(generation::layer_pixel(doc,info.id,i,j));
                }
            });
    }
    return frozen;
}

LinearRgbaImage Frozen::flatten() && {
    LinearRgbaImage image{width,height,{}};
    image.pixels.resize(std::size_t(width)*height);
    // composite() includes white paper. Removing white from a rounded
    // composite loses edge chroma. Instead start from transparent black.
    for (auto& layer : layers) {
        const auto info = layer.info;
        if (!info.visible || !info.opacity) continue;
        consume(layer,width,height,[&](std::size_t dst, color::Rgba16 src) {
            if (info.opacity!=65535) src = color::mix_swatches({},src,info.opacity);
            image.pixels[dst] = color::source_over(src,image.pixels[dst]);
        });
    }
    return image;
}

PsdLayers Frozen::expand() && {
    if (output!=Output::Psd)
        throw std::invalid_argument("PNG capture lacks hidden layers and PSD metadata");
    const auto profile = has_color ? psd::MergedImage::StraightSrgb : psd::MergedImage::WhiteMatte;
    PsdLayers frame{width,height,profile,{}};
    frame.layers.reserve(layers.size());
    for (auto& layer : layers) {
        const auto info = layer.info;
        const auto id = static_cast<std::uint32_t>(info.id);
        auto& dest = frame.layers.emplace_back(psd::DecodedLayer{
            id,id,std::move(layer.name),0,0,width,height,info.visible,byte_opacity(info),{}});
        dest.pixels.resize(std::size_t(width)*height);
        consume(layer,width,height,[&](std::size_t dst, color::Rgba16 src) {
            const auto p = color::to_srgb8(src);
            if (!p.a) {
                const auto at = u8" (" + digits(dst%width) + u8", " + digits(dst/width) + u8")";
                throw ExportError(layer_label(info.id)+at+u8" は PSD の 8 ビットで消えます。透過 PNG を利用できます");
            }
            dest.pixels[dst] = {p.r,p.g,p.b,p.a};
        });
    }
    return frame;
}

std::vector<std::uint8_t> PsdLayers::encode() const {
    std::vector<psd::Layer> views;
    views.reserve(layers.size());
    for (const auto& l : layers) {
        views.push_back({l.name,l.x,l.y,l.width,l.height,l.pixels,l.visible,l.opacity});
        views.back().id = l.id;
    }
    return psd::write_psd({width,height,views,merged});
}

bool PsdLayers::matches(const psd::ImportedPsd& saved) const {
    return saved.can_rewrite() && saved.has_merged_alpha() && saved.merged_image()==merged &&
           saved.width()==width && saved.height()==height &&
           std::ranges::equal(saved.layers(),layers);
}
} // namespace layerio

std::vector<std::uint8_t> encode_png(const core::Document& doc, PngBackground background) {
    layerio::check_png(doc);
    const bool color = generation::has_color(doc);
    if (background==PngBackground::Transparent ||
        (background==PngBackground::Automatic && color))
        return encode_linear_rgba_png(layerio::capture(doc,layerio::Output::Png).flatten());
    if (background!=PngBackground::WhitePaper && background!=PngBackground::Automatic)
        throw std::invalid_argument("unknown PNG background");
    const auto w = doc.layers().width(), h = doc.layers().height();
    if (!color) {
        std::vector<std::uint16_t> gray;
        gray.reserve(std::size_t(w)*h);
        for (int y=0; y<h; ++y) for (int x=0; x<w; ++x)
            gray.push_back(generation::composite(doc,x,y).r);
        return encode_png(gray,w,h);
    }
    LinearRgbaImage image{w,h,{}};
    image.pixels.reserve(std::size_t(w)*h);
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x)
        image.pixels.push_back(generation::composite(doc,x,y));
    return encode_linear_rgba_png(image);
}

std::vector<std::uint8_t> encode_psd(const core::Document& doc) {
    return layerio::capture(doc,layerio::Output::Psd).expand().encode();
}
} // namespace slopigment::studio::gui
