// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/render.hpp"
#include <stdexcept>
#include <vector>

namespace slopigment::studio::animation {
namespace {
std::uint16_t scale(std::uint16_t value, std::uint16_t factor) noexcept {
    return static_cast<std::uint16_t>((std::uint32_t{value} * factor + 32767u) / 65535u);
}
color::Rgba16 opacity(color::Rgba16 p, std::uint16_t factor) noexcept {
    return {scale(p.r,factor),scale(p.g,factor),scale(p.b,factor),scale(p.a,factor)};
}
struct VisibleLayer {
    core::LayerPixels pixels;
    std::uint16_t opacity;
};
}

void render_frame(const Timeline& timeline, Frame frame, Bounds region,
                  std::span<color::Rgba16> output, std::size_t stride) {
    if (frame >= timeline.frame_count() || region.left < 0 || region.top < 0 ||
        region.right > timeline.width() || region.bottom > timeline.height() || region.empty())
        throw std::invalid_argument("invalid frame or render bounds");
    const auto width = static_cast<std::size_t>(region.right-region.left);
    const auto height = static_cast<std::size_t>(region.bottom-region.top);
    if (stride<width || output.size()<width || height-1>(output.size()-width)/stride)
        throw std::invalid_argument("invalid frame stride or storage");
    // Borrow each visible non-paper layer once, not once per output pixel.
    std::vector<VisibleLayer> layers;
    for (auto cel : timeline.exposed_cels(frame)) {
        const auto& document=*timeline.document(cel);
        for (std::size_t i=1;i<document.layers().layer_count();++i) {
            const auto info=document.layers().layer_at(i);
            if (info.visible && info.opacity)
                layers.push_back({core::LayerPixels::at(document.layers(),i),info.opacity});
        }
    }
    for (int y=region.top;y<region.bottom;++y) {
        auto row=output.subspan(static_cast<std::size_t>(y-region.top)*stride,width);
        for (int x=region.left;x<region.right;++x) {
            color::Rgba16 result{};
            for (const auto& layer:layers) {
                const auto p=layer.pixels.pixel(x,y);
                if (p.a) result=color::source_over(opacity(p,layer.opacity),result);
            }
            row[static_cast<std::size_t>(x-region.left)]=result;
        }
    }
}
color::Rgba16 frame_pixel(const Timeline& timeline,Frame frame,int x,int y) {
    if (x<0 || y<0 || x>=timeline.width() || y>=timeline.height())
        throw std::invalid_argument("invalid frame pixel");
    color::Rgba16 result{};
    render_frame(timeline,frame,{x,y,x+1,y+1},std::span<color::Rgba16>{&result,1},1);
    return result;
}
}
