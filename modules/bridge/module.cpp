// SPDX-License-Identifier: Apache-2.0
#include "modules/bridge/module.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace slopigment::studio::bridge {
namespace {

constexpr std::uint8_t nearest_byte(std::uint16_t value) {
    return static_cast<std::uint8_t>((value + 128u) / 257u);
}

std::size_t checked_area(int width, int height, std::size_t count, std::size_t limit) {
    // Match Canvas dimensions. Divide before multiplying to bound the whole stack.
    if (width < 1 || height < 1 || width > 32768 || height > 32768 || !count)
        throw std::invalid_argument("invalid ink stack dimensions or layer count");
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (w > limit / count / h || w > std::vector<Rgba8>{}.max_size() / h)
        throw std::length_error("ink stack exceeds pixel limit");
    return w * h;
}

// Preserve the given UTF-8 bytes, including distinct spellings of the same label.
bool valid_name(std::string_view text) {
    if (text.empty()) return false;
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (!first) return false;
        if (first < 0x80) continue;
        if (first < 0xc2 || first > 0xf4) return false;
        const std::size_t tail = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (tail > text.size() - i) return false;
        const auto second = static_cast<unsigned char>(text[i]);
        // Exclude overlong encodings, surrogates and values beyond U+10FFFF.
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90))
            return false;
        for (std::size_t j = 0; j < tail; ++j)
            if ((static_cast<unsigned char>(text[i++]) & 0xc0) != 0x80) return false;
    }
    return true;
}

std::string label_for(const LayerNames& names, LayerId id) {
    const auto it = names.by_id.find(id);
    if (it == names.by_id.end()) return "Layer " + std::to_string(id);
    if (!valid_name(it->second)) throw std::invalid_argument("invalid layer name");
    return it->second;
}

template<class Pixel>
std::size_t validate(const LayerStack<Pixel>& source, std::size_t limit) {
    const auto area = checked_area(source.width, source.height, source.layers.size(), limit);
    std::set<LayerId> ids;
    for (const auto& layer : source.layers) {
        if (layer.id == LayerModel::paper_id || !ids.insert(layer.id).second)
            throw std::invalid_argument("paper or duplicate ink ID");
        if (!valid_name(layer.name))
            throw std::invalid_argument("invalid layer name");
        if (layer.pixels.size() != area)
            throw std::invalid_argument("wrong number of pixels in layer");
    }
    if (!source.target.document || !ids.contains(source.target.layer))
        throw std::invalid_argument("missing document or selected ink layer");
    return area;
}

template<class Out, class In, class Convert>
LayerStack<Out> convert(const LayerStack<In>& source, std::size_t limit, Convert pixel) {
    const auto area = validate(source, limit);
    LayerStack<Out> result{source.width, source.height, source.target, {}};
    result.layers.reserve(source.layers.size());
    for (const auto& layer : source.layers) {
        result.layers.push_back({layer.id, layer.name, layer.opacity, layer.visible, layer.locked, {}});
        auto& output = result.layers.back().pixels;
        output.resize(area);
        std::transform(layer.pixels.begin(), layer.pixels.end(), output.begin(), pixel);
    }
    return result;
}

} // namespace

std::optional<Snapshot> capture(const core::Document& document, std::size_t pixel_limit) {
    return capture(document, LayerNames{document.target().document, {}}, pixel_limit);
}

std::optional<Snapshot> capture(const core::Document& document, const LayerNames& names,
                                std::size_t pixel_limit) {
    if (document.drawing()) return std::nullopt;
    const auto target = document.target();
    if (names.document != target.document || names.by_id.contains(LayerModel::paper_id))
        throw std::invalid_argument("invalid layer name table for document");
    const auto& model = document.layers();
    const auto count = model.layer_count() - 1; // index zero is always fixed white paper
    const auto area = checked_area(model.width(), model.height(), count, pixel_limit);
    Snapshot result{model.width(), model.height(), target, {}};
    result.layers.reserve(count);
    for (std::size_t index = 1; index < model.layer_count(); ++index) {
        const auto info = model.layer_at(index);
        result.layers.push_back({info.id, label_for(names, info.id), info.opacity,
                                 info.visible, document.locked(info.id), {}});
    }
    for (auto& layer : result.layers) {
        layer.pixels.resize(area);
        const auto& canvas = model.canvas(layer.id);
        if (!canvas.tile_count()) continue;
        auto out = layer.pixels.begin();
        for (int y = 0; y < model.height(); ++y)
            for (int x = 0; x < model.width(); ++x)
                *out++ = canvas.alpha(x, y);
    }
    return result;
}

Planes to_planes(const Snapshot& source, std::size_t pixel_limit) {
    return convert<Rgba8>(source, pixel_limit, [](std::uint16_t alpha) {
        return Rgba8{0, 0, 0, nearest_byte(alpha)};
    });
}

Snapshot from_planes(const Planes& source, std::size_t pixel_limit) {
    return convert<std::uint16_t>(source, pixel_limit, [](Rgba8 pixel) {
        if (pixel.r || pixel.g || pixel.b)
            throw std::domain_error("S3 ink cannot store nonblack RGB");
        return static_cast<std::uint16_t>(pixel.a * 257u);
    });
}

std::vector<CopyLayerCheck> inspect_copy(const Snapshot& source, std::size_t pixel_limit) {
    validate(source, pixel_limit);
    std::vector<CopyLayerCheck> report;
    report.reserve(source.layers.size());
    for (const auto& layer : source.layers) {
        auto& item = report.emplace_back();
        item.id = layer.id;
        item.locked = layer.locked;
        item.name_fits = layer.name.size() <= project::max_name_bytes;
        for (auto a : layer.pixels) {
            const auto byte = nearest_byte(a);
            if (a != byte * 257u) ++item.rounded;
            if (a && !byte) ++item.lost;
        }
    }
    return report;
}

RasterCopy::RasterCopy(project::Project&& project, std::uint64_t document)
    : project_(std::move(project)), document_(document) {}

RasterCopy RasterCopy::create(const Planes& planes, CopyInfo info) {
    if (!info.document || info.document == planes.target.document || !info.project_id)
        throw std::invalid_argument("expected a fresh document ID and a project ID");
    if (planes.layers.size() > project::max_layers)
        throw std::length_error("too many project layers");
    const auto area = validate(planes, default_pixel_limit);
    for (const auto& layer : planes.layers) {
        if (layer.id > info.last_layer_id)
            throw std::invalid_argument("issued layer ID missing from high water mark");
        if (layer.name.size() > project::max_name_bytes)
            throw std::length_error("project layer name too long");
        if (layer.locked)
            throw std::domain_error("project v1 cannot preserve layer locks");
    }

    project::Project result{static_cast<std::uint32_t>(planes.width),
                            static_cast<std::uint32_t>(planes.height), info.dpi,
                            planes.target.layer, info.last_layer_id, info.project_id, {}};
    result.layers.reserve(planes.layers.size());
    for (const auto& layer : planes.layers) {
        auto& out = result.layers.emplace_back(
            project::Layer{layer.id, layer.visible, layer.opacity, layer.name, {}});
        out.rgba.resize(4 * area);
        std::memcpy(out.rgba.data(), layer.pixels.data(), out.rgba.size());
    }
    return RasterCopy(std::move(result), info.document);
}

RasterCopy RasterCopy::open(std::span<const std::uint8_t> bytes, std::uint64_t document,
                            std::size_t byte_limit) {
    if (!document) throw std::invalid_argument("missing working document ID");
    project::Project result;
    const auto error = project::decode(bytes, result, byte_limit);
    if (error != project::Error::None) throw ProjectError(error);
    return RasterCopy(std::move(result), document);
}

RasterCopy::View RasterCopy::view() const & noexcept {
    return {{document_, revision_, project_.selected_id}, project_};
}

std::vector<std::uint8_t> RasterCopy::save(std::size_t byte_limit) const {
    std::vector<std::uint8_t> bytes;
    const auto error = project::encode(project_, bytes, byte_limit);
    if (error != project::Error::None) throw ProjectError(error);
    return bytes;
}

Verdict RasterCopy::check(Target expected) const {
    const auto status = check_proposal(view().target, expected, false);
    if (status == Verdict::Ready && revision_ == std::numeric_limits<std::uint64_t>::max())
        return Verdict::Invalid;
    return status;
}

project::Layer& RasterCopy::selected() {
    // Both creation paths validate membership, and selection is the only ID change.
    return *std::ranges::find(project_.layers, project_.selected_id, &project::Layer::id);
}

core::Result RasterCopy::select(Target expected, LayerId id) {
    if (auto status = check(expected); status != Verdict::Ready) return {status};
    if (expected.layer == id) return {Verdict::Ready};
    if (std::ranges::find(project_.layers, id, &project::Layer::id) == project_.layers.end())
        return {Verdict::Invalid};
    project_.selected_id = id;
    ++revision_;
    return {Verdict::Ready, {}, true};
}

core::Result RasterCopy::rename(Target expected, std::string_view name) {
    if (auto status = check(expected); status != Verdict::Ready) return {status};
    if (name.size() > project::max_name_bytes || (!name.empty() && !valid_name(name)))
        return {Verdict::Invalid};
    auto& layer = selected();
    if (layer.name == name) return {Verdict::Ready};
    layer.name = std::string(name); // name may itself refer to a substring of the layer
    ++revision_;
    return {Verdict::Ready, {}, true};
}

core::Result RasterCopy::paint(Target expected, std::span<const Sample> samples,
                               color::Srgba8 ink, Brush brush) {
    if (auto status = check(expected); status != Verdict::Ready) return {status};
    auto& layer = selected();
    const auto width = static_cast<int>(project_.width);
    const auto height = static_cast<int>(project_.height);
    if (!layer.visible || !layer.opacity || samples.empty() || brush.eraser ||
        brush.radius < 1 || brush.radius > Canvas::max_radius ||
        brush.spacing < 0 || brush.spacing > brush.radius)
        return {Verdict::Invalid};
    for (const auto& p : samples)
        if (!p.contact || p.x < 0 || p.y < 0 || p.x >= width || p.y >= height)
            return {Verdict::Invalid};
    if (!ink.a) return {Verdict::Ready};

    // The same brush as the ink document determines coverage, including
    // spacing, pressure gaps and edge clipping. Never draw into the source.
    Canvas coverage(width, height);
    const Bounds box = draw_stroke(coverage, brush, samples);
    if (box.empty()) return {Verdict::Ready};
    const int w = box.right - box.left, h = box.bottom - box.top;
    const auto row_bytes = 4 * static_cast<std::size_t>(w);
    std::vector<std::uint8_t> patch(row_bytes * static_cast<std::size_t>(h));
    auto row = [&](int y) { return patch.data() + static_cast<std::size_t>(y) * row_bytes; };
    auto original = [&](int y) {
        return layer.rgba.data() + 4 * static_cast<std::size_t>((y + box.top) * width + box.left);
    };
    for (int y = 0; y < h; ++y) std::memcpy(row(y), original(y), row_bytes);

    color::Surface surface(w, h);
    surface.import_srgb8(patch);
    const auto swatch = color::from_srgb8(ink);
    Bounds damage;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int px = box.left + x, py = box.top + y;
            const auto a = coverage.alpha(px, py);
            if (!a) continue;
            const auto before = surface.pixel(x, y);
            surface.blend_pixel(x, y, color::mix_swatches({}, swatch, a));
            const auto after = surface.pixel(x, y);
            if (after == before) continue;
            // Do not round-trip untouched bytes through premultiplied colour.
            // In particular a mark below the first alpha step must not erase RGB.
            const auto p = color::to_srgb8(after);
            auto* dst = row(y) + 4 * x;
            if (!p.a || p == color::Srgba8{dst[0], dst[1], dst[2], dst[3]}) continue;
            dst[0] = p.r;
            dst[1] = p.g;
            dst[2] = p.b;
            dst[3] = p.a;
            damage.include({px, py, px + 1, py + 1});
        }
    }
    if (damage.empty()) return {Verdict::Ready};
    // All validation, colour work and allocations succeeded. Publish once.
    for (int y = 0; y < h; ++y) std::memcpy(original(y), row(y), row_bytes);
    ++revision_;
    return {Verdict::Ready, damage, true};
}

PsdCheck RasterCopy::inspect_psd() const {
    PsdCheck report{project_.width <= 30000 && project_.height <= 30000, project_.dpi != 0, {}};
    report.layers.reserve(project_.layers.size());
    for (const auto& layer : project_.layers) {
        auto& item = report.layers.emplace_back();
        item.id = layer.id;
        // Names are already valid UTF-8. Count leading bytes only. The PSD
        // writer alone chooses legacy aliases and encodes the Unicode name.
        for (char ch : layer.name) {
            const auto byte = static_cast<unsigned char>(ch);
            if ((byte & 0xc0) == 0x80) continue;
            ++item.scalars;
            item.utf16_units += byte >= 0xf0 ? 2u : 1u;
        }
        item.duplicate_name = std::ranges::any_of(project_.layers, [&](const auto& other) {
            return layer.id != other.id && layer.name == other.name;
        });
        item.name_fits = item.utf16_units <= 255;
        item.opacity = nearest_byte(layer.opacity);
        item.opacity_rounded = layer.opacity != item.opacity * 257u;
    }
    return report;
}

std::vector<std::uint8_t> RasterCopy::export_psd(PsdOptions options) const {
    const auto report = inspect_psd();
    if (!report.dimensions_fit) throw std::invalid_argument("canvas exceeds PSD v1 extent");
    if (report.omits_dpi && !options.allow_omit_dpi)
        throw std::domain_error("PSD writer cannot retain resolution");
    for (const auto& item : report.layers) {
        if (!item.name_fits) throw std::invalid_argument("PSD name too long for layer " +
                                                         std::to_string(item.id));
        if (item.opacity_rounded && !options.allow_round_opacity)
            throw std::domain_error("PSD would round opacity of layer " + std::to_string(item.id));
    }

    // Reject even the raw sample cost before staging views. Exact file size
    // and all format checks stay in write_psd.
    const auto count = project_.layers.size();
    const auto limit = std::min(options.byte_limit, psd::max_file_bytes);
    if (project_.layers.front().rgba.size() > limit / (count + 1))
        throw std::length_error("PSD planes exceed output limit");
    const auto w = static_cast<int>(project_.width), h = static_cast<int>(project_.height);
    std::vector<std::u8string> names(count);
    std::vector<std::vector<psd::Rgba8>> images(count);
    std::vector<psd::Layer> layers(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& layer = project_.layers[i];
        names[i].assign(layer.name.begin(), layer.name.end());
        const auto& bytes = layer.rgba;
        auto& pixels = images[i];
        pixels.reserve(bytes.size() / 4);
        for (std::size_t j = 0; j < bytes.size(); j += 4)
            pixels.push_back({bytes[j], bytes[j + 1], bytes[j + 2], bytes[j + 3]});
        layers[i] = {names[i], 0, 0, w, h, pixels, layer.visible, report.layers[i].opacity};
    }
    return psd::write_psd({w, h, layers}, limit);
}

std::span<const Operation> operations() noexcept {
    // Examples form one sequence on a blank two-layer 5x5 document (ID 11).
    static constexpr Argument doc{"document", "core.Document", "", "idle", "11"};
    static constexpr Argument pixels{"pixel_limit", "size_t", "px", ">=sum(area)", "50", "134217728"};
    static constexpr Argument planes{"source", "Planes", "RGBA8", "straight", "bridge.to_planes"};
    static constexpr Argument self{"self", "RasterCopy", "", "open", "12"};
    static constexpr Argument budget{"byte_limit", "size_t", "B", "0..537919488", "4096", "269484032"};
    static constexpr Argument capture_args[]{doc, pixels};
    static constexpr Argument named_args[]{
        doc, {"names", "LayerNames", "UTF-8", "same document, nonzero IDs, no NUL", "11/2=線"}, pixels};
    static constexpr Argument ink_args[]{
        {"source", "Snapshot", "alpha16", "1..32768 px/side", "bridge.capture_named"}, pixels};
    static constexpr Argument reverse_args[]{
        {"source", "Planes", "RGBA8", "RGB=0 even if A=0", "bridge.to_planes"}, pixels};
    static constexpr Argument create_args[]{
        planes, {"info.document", "u64", "ID", "fresh, >0", "12"},
        {"info.project_id", "u64", "ID", ">0", "91"},
        {"info.last_layer_id", "u64", "ID", ">=max(issued)", "2"},
        {"info.dpi", "u32", "dpi", "0=unknown", "0", "0"}};
    static constexpr Argument view_args[]{self};
    static constexpr Argument select_args[]{
        self, {"expected", "Target", "document/revision/layer", "current", "12/0/2"},
        {"id", "u64", "ID", "existing layer", "1"}};
    static constexpr Argument rename_args[]{
        self, {"expected", "Target", "document/revision/layer", "current", "12/1/1"},
        {"name", "UTF-8", "B", "0..1024, no NUL", "彩色"}};
    static constexpr Argument paint_args[]{
        self, {"expected", "Target", "document/revision/layer", "current, visible, opacity>0", "12/2/1"},
        {"samples[].x", "int", "document px", "0..width-1", "2"},
        {"samples[].y", "int", "document px", "0..height-1", "3"},
        {"samples[].pressure", "u16", "calibrated", "0..65535", "65535"},
        {"samples[].contact", "bool", "", "true", "true"},
        {"ink.r", "u8", "sRGB", "0..255", "12"},
        {"ink.g", "u8", "sRGB", "0..255", "34"},
        {"ink.b", "u8", "sRGB", "0..255", "56"},
        {"ink.a", "u8", "alpha", "0..255", "255"},
        {"brush.radius", "int", "px", "1..1024", "1", "1"},
        {"brush.spacing", "int", "px", "0=auto, 1..radius", "0", "0"},
        {"brush.eraser", "bool", "", "false", "false", "false"}};
    static constexpr Argument save_args[]{self, budget};
    static constexpr Argument open_args[]{
        {"bytes", "u8[]", "B", "SLPJ v1", "bridge.save"},
        {"document", "u64", "ID", "fresh, >0", "13"}, budget};
    static constexpr Argument reopened{"self", "RasterCopy", "", "open", "13"};
    static constexpr Argument inspect_args[]{reopened};
    static constexpr Argument export_args[]{
        reopened, {"allow_omit_dpi", "bool", "", "false|true", "false", "false"},
        {"allow_round_opacity", "bool", "", "false|true", "false", "false"},
        {"byte_limit", "size_t", "B", "0..2147483647", "4096", "268435456"}};

    using enum Access;
    constexpr auto conversion = "invalid_argument / length_error。入力と展開量を確認";
    constexpr auto busy = "接触中は空。離筆後に再取得。名前と展開量も確認";
    constexpr auto edit = "Stale は再読取と再確認。Invalid は対象と引数を修正";
    static constexpr Operation entries[]{
        {"bridge.capture", "確定済みの全描画層を複製", Read, capture_args, "Snapshot?", busy,
         static_cast<Capture>(&capture)},
        {"bridge.capture_named", "層 ID ごとの名前を付けて複製", Read, named_args, "Snapshot?", busy,
         static_cast<NamedCapture>(&capture)},
        {"bridge.inspect_copy", "層別に階調の変化と保存できない属性を点検", Read, ink_args,
         "CopyLayerCheck[]", conversion, &inspect_copy},
        {"bridge.to_planes", "黒のαを丸めて独立した RGBA8 面を作成", Read, ink_args,
         "Planes", conversion, &to_planes},
        {"bridge.from_planes", "黒のαを 257 倍して複製", Read, reverse_args,
         "Snapshot", "非黒は domain_error。色を保つには create を使用", &from_planes},
        {"bridge.create", "別の作業文書に通常ラスタ層を作成", CreateCopy, create_args,
         "RasterCopy", "ロックは domain_error。原画を保ち、ID と層の制限を確認", &RasterCopy::create},
        {"bridge.view", "作業対象と原稿を読取専用で参照", Read, view_args,
         "View", "編集する前に参照を終了", static_cast<ReadView>(&RasterCopy::view)},
        {"bridge.select", "層を ID で選択", EditCopy, select_args, "core.Result", edit, &RasterCopy::select},
        {"bridge.rename", "選択層の名前を変更", EditCopy, rename_args, "core.Result", edit, &RasterCopy::rename},
        {"bridge.paint", "左上原点の接触列を 1 点以上指定し、選択層に一筆で重ねる", EditCopy, paint_args,
         "core.Result", "Stale は再確認。Invalid は接触列と層、length_error は範囲を見直す", &RasterCopy::paint},
        {"bridge.save", "層付き複製を保存用に符号化", Read, save_args,
         "SLPJ:u8[]", "ProjectError.code で予算と空き容量を確認", &RasterCopy::save},
        {"bridge.open", "原稿を新しい作業文書として開く", CreateCopy, open_args,
         "RasterCopy", "ProjectError.code で入力と予算を確認。正常な列から再開", &RasterCopy::open},
        {"bridge.inspect_psd", "層名・不透明度・寸法・解像度を点検", Read, inspect_args,
         "PsdCheck", "全層の報告を確認してから出力", &RasterCopy::inspect_psd},
        {"bridge.export_psd", "白紙を除く通常ラスタ層を PSD に出力", Read, export_args,
         "PSD:u8[]", "inspect_psd で層と情報損失を確認。length_error は予算を確認", &RasterCopy::export_psd}
    };
    return entries;
}

const Operation* lookup(std::string_view id, std::uint16_t version) noexcept {
    for (const auto& op : operations())
        if (op.id == id && op.version == version) return &op;
    return nullptr;
}

} // namespace slopigment::studio::bridge
