// SPDX-License-Identifier: Apache-2.0
#include "strokes.hpp"
#include "tools/assistant/schema.hpp"
#include <algorithm>
#include <cstdlib>

namespace slopigment::studio::creative::direct {
namespace {
using assistant::Json;
using codex::native::Budget;
constexpr int max_strokes = 128, max_path = 128;
constexpr std::size_t max_points = 1024, max_tiles = 1024;
constexpr std::uint64_t max_area = 32ull * 1024 * 1024;

Json stroke_schema(int width, int height) {
    using namespace assistant::schema;
    const auto point = record({
        {"x",integer(0,width-1)}, {"y",integer(0,height-1)},
        {"pressure",integer(0,65535,"65535 is full pressure. Zero lifts the pen and breaks the path.")}});
    const auto ink = record({
        {"r",integer(0,255)}, {"g",integer(0,255)}, {"b",integer(0,255)}, {"a",integer(1,255)}},
        "Straight sRGB and alpha. 255 is opaque.");
    const auto stroke = record({
        {"color",ink}, {"width",integer(1,128,"Diameter in px, rounded up to an even diameter.")},
        {"points",array(point,1,max_path,"Ordered vertices, or one point for a dot.")}});
    return record({{"strokes",array(stroke,1,max_strokes,"Draw back to front, 1024 points total at most.")}});
}

struct Path {
    color::RoundBrush brush;
    std::vector<Sample> points;
};

// Equal intervals on the dominant axis. Include every vertex, even for a
// stationary pressure change. Never bridge a pen lift.
int steps(Sample a, Sample b, int radius) {
    if (!b.pressure) return 0;
    if (!a.pressure) return 1;
    const int distance = std::max(std::abs(a.x-b.x),std::abs(a.y-b.y));
    const int spacing = std::max(1,radius/4);
    return std::max(1,(distance+spacing-1)/spacing);
}

std::vector<Path> paths(const Json& drawing, Budget budget) {
    std::vector<Path> result;
    std::size_t count{};
    std::uint64_t dabs{}, area{};
    for (const auto& stroke : drawing.at("strokes").list()) {
        budget.check();
        const auto& points = stroke.at("points").list();
        if ((count += points.size()) > max_points) throw Failure::Limit;
        const auto& color = stroke.at("color");
        const auto byte = [&](const char* key) { return std::uint8_t(color.at(key).as_int()); };
        const int radius = (stroke.at("width").as_int()+1)/2;
        const auto ink = color::from_srgb8({byte("r"),byte("g"),byte("b"),byte("a")});
        auto& path = result.emplace_back();
        path.brush = {ink,radius,65535,65535,color::Overlap::Peak};
        path.points.reserve(points.size());
        Sample previous{};
        for (const auto& p : points) {
            const Sample sample{p.at("x").as_int(),p.at("y").as_int(),
                                std::uint16_t(p.at("pressure").as_int()),true};
            const auto n = std::uint64_t(steps(previous,sample,radius));
            const auto side = std::uint64_t(2*radius+1);
            dabs += n;
            area += n*side*side;
            if (dabs > color::DabPainter::max_dabs || area > max_area) throw Failure::Limit;
            path.points.push_back(sample);
            previous = sample;
        }
    }
    if (!dabs) throw Failure::NoInk;
    return result;
}

void draw(color::DabPainter& painter, color::StrokeKey key, const Path& path, Budget budget) {
    // Bound each native call, including wide brushes. A single stroke keeps
    // the same peak-coverage mask across packets and self-intersections.
    const int side = 2*path.brush.radius+1;
    const auto batch = std::size_t(std::min(512,262144/(side*side)));
    std::vector<color::Dab> packet;
    packet.reserve(batch);
    std::size_t first{};
    const auto flush = [&](bool last) {
        budget.check();
        using enum color::Phase;
        const auto phase = last ? (first ? Finish : Single) : (first ? Append : Begin);
        const auto result = painter.paint({key,path.brush,packet,phase,first});
        if (result.status != color::PaintStatus::Ok) throw Failure::Limit;
        first += packet.size();
        packet.clear();
    };
    Sample from{};
    for (const auto to : path.points) {
        const int n = steps(from,to,path.brush.radius);
        for (int i=1; i<=n; ++i) {
            if (packet.size()==batch) flush(false);
            const auto interpolate = [=](int a, int b) {
                return int((std::int64_t(a)*(n-i)+std::int64_t(b)*i+n/2)/n);
            };
            packet.push_back({{interpolate(from.x,to.x),interpolate(from.y,to.y),
                               std::uint16_t(interpolate(from.pressure,to.pressure)),true}});
        }
        from = to;
    }
    if (!packet.empty()) flush(true);
}

bool visible(const gui::RgbaImage& image, const std::optional<gui::RgbaImage>& context, Budget budget) {
    // Compare the actual returned bytes. A nonzero 16-bit mark can round
    // away on export or be invisible on an already opaque patch of that ink.
    for (std::size_t i=0; i<image.rgba.size(); i+=4) {
        if (i%65536==0) budget.check();
        if (!image.rgba[i+3]) continue;
        if (!context) return true;
        const auto pixel = [i](const auto& bytes) {
            return color::Srgba8{bytes[i],bytes[i+1],bytes[i+2],bytes[i+3]};
        };
        const auto base = pixel(context->rgba);
        const auto over = color::source_over(color::from_srgb8(pixel(image.rgba)),color::from_srgb8(base));
        if (color::to_srgb8(over) != base) return true;
    }
    return false;
}
} // namespace

Drawing::Drawing(Bounds region)
    : width(region.right-region.left), height(region.bottom-region.top),
      schema(stroke_schema(width,height)) {}

gui::RgbaImage Drawing::render(std::string_view answer, const std::optional<gui::RgbaImage>& context,
                               Budget budget) const {
    budget.check();
    // Validate the complete response and its expanded cost before the first dab.
    const auto strokes = paths(assistant::schema::checked(assistant::parse(answer),schema),budget);
    color::Surface surface(width,height,max_tiles);
    Target local{1,0,1};
    color::DabPainter painter(surface,local);
    std::uint64_t id{};
    for (const auto& path : strokes)
        draw(painter,{local,Origin::Assistant,1,++id},path,budget);
    budget.check();
    gui::RgbaImage result{width,height,{}};
    result.rgba.resize(std::size_t(width)*std::size_t(height)*4);
    surface.export_srgb8(result.rgba);
    if (!visible(result,context,budget)) throw Failure::NoInk;
    return result;
}
} // namespace slopigment::studio::creative::direct
