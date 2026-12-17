// SPDX-License-Identifier: Apache-2.0
#include "modules/project/wire.hpp"
#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace slopigment::studio::project {
using namespace wire;

// CRC-32 over the header and all records. Table k advances one byte's
// contribution through k more bytes, so eight lookups can run independently.
std::uint32_t wire::checksum(Bytes bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::array<std::uint32_t, 256>, 8> entries{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto r = i;
            for (int bit = 0; bit < 8; ++bit)
                r = (r >> 1) ^ ((r & 1u) ? 0xedb88320u : 0u);
            entries[0][i] = r;
        }
        for (std::size_t k = 1; k < entries.size(); ++k)
            for (std::size_t i = 0; i < entries[k].size(); ++i) {
                const auto r = entries[k - 1][i];
                entries[k][i] = (r >> 8) ^ entries[0][r & 255u];
            }
        return entries;
    }();
    std::uint32_t crc = 0xffffffffu;
    std::uint64_t word;
    while (read(bytes, word)) {
        word ^= crc;
        crc = 0;
        for (std::size_t i = table.size(); i != 0; --i) {
            crc ^= table[i - 1][word & 255u];
            word >>= 8;
        }
    }
    for (auto b : bytes) crc = table[0][(crc ^ b) & 255u] ^ (crc >> 8);
    return ~crc;
}

namespace {
constexpr std::uint8_t straight_rgba8 = 1;
constexpr std::size_t header_bytes = 48;
constexpr std::size_t layer_fields = 13;

struct Layout {
    std::size_t plane_bytes{};
    std::size_t total{};
};

Error measure(const auto& p, std::size_t count, std::size_t limit, Layout& layout) {
    if (!p.width || !p.height || p.width > max_side || p.height > max_side)
        return Error::InvalidCanvas;
    if (!p.project_id) return Error::InvalidProjectId;
    if (!count) return Error::InvalidLayer;
    if (count > max_layers) return Error::LimitExceeded;

    // After checking both sides and the count, even 256 full planes fit in u64.
    const auto plane = std::uint64_t{4} * p.width * p.height;
    const auto total = header_bytes + count * (layer_fields + plane) + checksum_bytes;
    if (total > limit) return Error::LimitExceeded;
    layout = {static_cast<std::size_t>(plane), static_cast<std::size_t>(total)};
    return Error::None;
}

// Check the same invariants on owning layers and on borrowed input ranges.
Error check_layers(const auto& p, const auto& layers, std::size_t limit, Layout& layout) {
    bool selected = false;
    for (auto it = layers.begin(); it != layers.end(); ++it) {
        if (it->id == Project::paper_id || it->id > p.last_layer_id ||
            std::any_of(layers.begin(), it, [&](const auto& l) { return l.id == it->id; }) ||
            it->rgba.size() != layout.plane_bytes) return Error::InvalidLayer;
        selected |= it->id == p.selected_id;
        if (it->name.size() > max_name_bytes || it->name.size() > limit - layout.total)
            return Error::LimitExceeded;
        if (!LayerModel::valid_name(it->name)) return Error::InvalidName;
        layout.total += it->name.size();
    }
    return selected ? Error::None : Error::InvalidLayer;
}

struct LayerView {
    LayerId id;
    std::uint8_t visible;
    std::uint16_t opacity;
    std::string_view name;
    Bytes rgba;
};

Error inspect_v1(Bytes bytes, Index& p, std::size_t limit) noexcept {
    auto& count = p.count;
    if (bytes.size() > limit) return Error::LimitExceeded;
    const auto original = bytes;
    if (bytes.size() < magic.size()) return Error::Truncated;
    if (!std::equal(magic.begin(), magic.end(), bytes.begin())) return Error::BadMagic;
    bytes = bytes.subspan(magic.size());
    std::uint16_t version;
    if (!read(bytes, version)) return Error::Truncated;
    if (version != format_version) return Error::UnsupportedVersion;

    std::uint8_t format, paper;
    if (!read(bytes, format) || !read(bytes, paper) || !read(bytes, p.width) ||
        !read(bytes, p.height) || !read(bytes, p.dpi) || !read(bytes, count) ||
        !read(bytes, p.selected_id) || !read(bytes, p.last_layer_id) ||
        !read(bytes, p.project_id)) return Error::Truncated;
    if (format != straight_rgba8 || paper != fixed_white) return Error::InvalidCanvas;

    Layout layout;
    if (auto e = measure(p, count, limit, layout); e != Error::None) return e;
    std::array<LayerView, max_layers> views;
    auto layers = std::span{views}.first(count);
    for (auto& layer : layers) {
        std::uint16_t length;
        if (!read(bytes, layer.id) || !read(bytes, layer.visible) ||
            !read(bytes, layer.opacity) || !read(bytes, length)) return Error::Truncated;
        if (layer.visible > 1) return Error::InvalidLayer;
        if (length > max_name_bytes) return Error::LimitExceeded;
        if (length > bytes.size()) return Error::Truncated;
        layer.name = {reinterpret_cast<const char*>(bytes.data()), length};
        bytes = bytes.subspan(length);
        if (layout.plane_bytes > bytes.size()) return Error::Truncated;
        layer.rgba = bytes.first(layout.plane_bytes);
        bytes = bytes.subspan(layout.plane_bytes);
    }
    std::uint32_t stored;
    if (!read(bytes, stored)) return Error::Truncated;
    if (!bytes.empty()) return Error::TrailingData;
    if (auto e = check_layers(p, layers, limit, layout); e != Error::None) return e;
    if (checksum(original.first(original.size() - checksum_bytes)) != stored)
        return Error::ChecksumMismatch;

    p.rgba = true;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& layer = layers[i];
        p.layers[i] = {{layer.id, layer.visible != 0, layer.opacity}, layer.name};
        p.data[i] = layer.rgba;
    }
    return Error::None;
}
} // namespace

Error wire::inspect_native(Bytes bytes, Index& index, std::size_t limit, std::size_t tile_bytes) noexcept {
    if (bytes.size() > limit) return Error::LimitExceeded;
    if (bytes.size() < magic.size()) return Error::Truncated;
    if (!std::equal(magic.begin(), magic.end(), bytes.begin())) return Error::BadMagic;
    const auto original = bytes;
    bytes = bytes.subspan(magic.size());
    std::uint16_t version;
    if (!read(bytes, version)) return Error::Truncated;
    const bool mixed = version == color_version;
    if (!mixed && version != native_version) return Error::UnsupportedVersion;
    std::uint8_t format, paper;
    std::uint16_t tile_side, features;
    std::uint32_t remaining;
    if (!read(bytes, format) || !read(bytes, paper) || !read(bytes, index.width) ||
        !read(bytes, index.height) || !read(bytes, index.dpi) || !read(bytes, index.count) ||
        !read(bytes, index.selected_id) || !read(bytes, index.last_layer_id) || !read(bytes, index.project_id) ||
        !read(bytes, tile_side) || !read(bytes, features) || !read(bytes, remaining))
        return Error::Truncated;
    if (mixed && format != mixed_rgba16) return Error::UnsupportedVersion;
    if ((!mixed && format != black_alpha16) || paper != fixed_white || tile_side != side || features)
        return Error::Unsupported;
    if (!index.width || index.width > project::max_side ||
        !index.height || index.height > project::max_side) return Error::InvalidCanvas;
    if (!index.project_id) return Error::InvalidProjectId;
    if (!index.count) return Error::InvalidLayer;
    auto units = tile_limit(tile_bytes); // one full ink tile, even at a clipped edge
    if (index.count > project::max_layers || remaining > units)
        return Error::LimitExceeded;

    index.rgba = false;
    std::size_t colors = 0;
    bool color_layer = false;
    const auto columns = (index.width + side - 1) / side;
    const auto rows = (index.height + side - 1) / side;
    bool selected = false;
    for (std::size_t i = 0; i < index.count; ++i) {
        auto& layer = index.layers[i];
        std::uint16_t flags;
        std::uint32_t length, count;
        if (!read(bytes, layer.info.id) || !read(bytes, flags) || !read(bytes, layer.info.opacity) ||
            !read(bytes, length) || !read(bytes, count)) return Error::Truncated;
        if (flags > (mixed ? 7 : 3)) return Error::Unsupported;
        index.color[i] = (flags & color_flag) != 0;
        color_layer |= index.color[i];
        if (!layer.info.id || layer.info.id > index.last_layer_id || count > remaining ||
            count > columns * rows) return Error::InvalidLayer;
        for (std::size_t j = 0; j < i; ++j)
            if (layer.info.id == index.layers[j].info.id) return Error::InvalidLayer;
        selected |= layer.info.id == index.selected_id;
        layer.info.visible = (flags & 1) != 0;
        index.locked[i] = (flags & 2) != 0;
        if (length > project::max_name_bytes) return Error::LimitExceeded;
        if (length > bytes.size()) return Error::Truncated;
        layer.name = {reinterpret_cast<const char*>(bytes.data()), length};
        if (!LayerModel::valid_name(layer.name)) return Error::InvalidName;
        bytes = bytes.subspan(length);

        remaining -= count;
        const auto start = bytes;
        std::uint32_t previous = 0;
        for (std::uint32_t n = 0; n < count; ++n) {
            const auto record = bytes;
            std::uint16_t x, y;
            std::uint32_t size, stored;
            if (!read(bytes, x) || !read(bytes, y) || !read(bytes, size)) return Error::Truncated;
            if (x >= columns || y >= rows || (n && y * columns + x <= previous))
                return Error::InvalidLayer;
            previous = y * columns + x;
            const auto shape = extent(static_cast<int>(index.width), static_cast<int>(index.height), x, y);
            const bool rgba = index.color[i] && size == 4 * shape.bytes();
            if (!rgba && size != shape.bytes()) return Error::InvalidLayer;
            const auto cost = rgba ? 4u : 1u;
            if (cost > units || (rgba && ++colors > max_color_tiles)) return Error::LimitExceeded;
            units -= cost;
            if (size > bytes.size()) return Error::Truncated;
            auto samples = bytes.first(size);
            bytes = bytes.subspan(size);
            if (!read(bytes, stored)) return Error::Truncated;
            if (checksum(record.first(8 + size)) != stored) return Error::ChecksumMismatch;
            if (rgba) {
                // No clamping or implicit straight-to-premultiplied conversion.
                // The exact length above guarantees complete groups of four.
                while (!samples.empty()) {
                    std::uint16_t r{}, g{}, b{}, a{};
                    read(samples,r); read(samples,g); read(samples,b); read(samples,a);
                    if (r > a || g > a || b > a) return Error::InvalidLayer;
                }
            }
        }
        index.data[i] = start.first(start.size() - bytes.size());
    }
    if (remaining || !selected || mixed != color_layer) return Error::InvalidLayer;
    std::uint32_t stored;
    if (!read(bytes, stored)) return Error::Truncated;
    if (!bytes.empty()) return Error::TrailingData;
    return checksum(original.first(original.size() - checksum_bytes)) == stored
        ? Error::None : Error::ChecksumMismatch;
}

Error wire::inspect(Bytes bytes, Index& index, std::size_t limit, std::size_t tile_bytes) noexcept {
    const auto result = inspect_v1(bytes, index, limit);
    if (result != Error::UnsupportedVersion) return result;
    return inspect_native(bytes, index, limit, tile_bytes);
}

Error wire::parse(Bytes bytes, Project& output, std::size_t limit, bool materialize) {
    Index index;
    if (!materialize) {
        // Recovery only needs a checked identity and ID high water.
        if (auto e = inspect(bytes, index, limit, max_bytes); e != Error::None) return e;
        output.project_id = index.project_id;
        output.last_layer_id = index.last_layer_id;
        return Error::None;
    }
    // A v1 Project can never stand in for a native alpha16 document.
    if (auto e = inspect_v1(bytes, index, limit); e != Error::None) return e;
    Project next{index.width, index.height, index.dpi, index.selected_id,
                 index.last_layer_id, index.project_id, {}};
    next.layers.reserve(index.count);
    for (std::size_t i = 0; i < index.count; ++i) {
        const auto& [info, name] = index.layers[i];
        const auto rgba = index.data[i];
        next.layers.push_back({info.id, info.visible, info.opacity, std::string(name),
                               {rgba.begin(), rgba.end()}});
    }
    static_assert(std::is_nothrow_move_assignable_v<Project>);
    output = std::move(next);
    return Error::None;
}

std::optional<LayerId> Project::next_layer_id() const noexcept {
    if (last_layer_id == std::numeric_limits<LayerId>::max()) return std::nullopt;
    return last_layer_id + 1;
}

Error encode(const Project& source, std::vector<std::uint8_t>& destination,
             std::size_t byte_limit) noexcept try {
    const auto limit = std::min(byte_limit, max_bytes);
    const auto count = source.layers.size();
    Layout layout;
    if (auto e = measure(source, count, limit, layout); e != Error::None) return e;
    if (auto e = check_layers(source, source.layers, limit, layout); e != Error::None) return e;

    std::vector<std::uint8_t> bytes;
    bytes.reserve(layout.total);
    bytes.insert(bytes.end(), magic.begin(), magic.end());
    write(bytes, format_version);
    write(bytes, straight_rgba8);
    write(bytes, fixed_white);
    write(bytes, source.width);
    write(bytes, source.height);
    write(bytes, source.dpi);
    write(bytes, static_cast<std::uint32_t>(count));
    write(bytes, source.selected_id);
    write(bytes, source.last_layer_id);
    write(bytes, source.project_id);
    for (const auto& layer : source.layers) {
        write(bytes, layer.id);
        write(bytes, static_cast<std::uint8_t>(layer.visible));
        write(bytes, layer.opacity);
        write(bytes, static_cast<std::uint16_t>(layer.name.size()));
        bytes.insert(bytes.end(), layer.name.begin(), layer.name.end());
        bytes.insert(bytes.end(), layer.rgba.begin(), layer.rgba.end());
    }
    write(bytes, checksum(bytes));
    destination.swap(bytes);
    return Error::None;
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

Error decode(Bytes source, Project& destination, std::size_t byte_limit) noexcept try {
    return parse(source, destination, std::min(byte_limit, max_bytes));
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

bool checkpoint_due(const Status& status, std::uint64_t revision,
                    std::uint64_t elapsed_ms, std::uint64_t interval_ms) noexcept {
    return interval_ms && elapsed_ms >= interval_ms && status.access != Access::Read &&
           !status.detached && !status.uncertain &&
           !status.recovery_pending &&
           (!status.saved || revision > *status.saved) &&
           (!status.recovery || revision > *status.recovery);
}

Error Session::open(const Binding& binding, Source source, Project& output) noexcept {
    return start(binding, source, &output, nullptr);
}

Error Session::open_payload(const Binding& binding, Source source, std::vector<std::uint8_t>& output) noexcept {
    return start(binding, source, nullptr, &output);
}

std::string_view operation_types() noexcept {
    // Inputs are required unless a default is given. References in examples
    // denote values supplied by the host, never a path or executable text.
    return R"json({
      "version":1,"required":"all inputs except defaults","device":"none",
      "history":"none","undo":false,"result":"Error","success":"None",
      "coordinates":"document px, top left, rows down, columns right",
      "unsupported":["pages","panels","cels","timeline","text","masks","locks","pen events","undo history"],
      "types":{
        "id":{"type":"uint64","min":1},"revision":{"type":"uint64","min":0,"unit":"committed edit"},
        "ms":{"type":"uint64","min":0,"unit":"ms"},"bool":{"type":"boolean"},
        "limit":{"type":"size_t","unit":"byte","default":269484032,"clamp":537919488},
        "bytes":{"type":"SLPJ","version":1,"maxBytes":537919488},
        "Layer":{"id":"id","visible":"bool","opacity":"uint16","name":"UTF-8, no NUL, 0..1024 bytes",
                 "rgba":"straight RGBA8, width * height * 4 bytes"},
        "Project":{"project_id":"id","width":"1..32768 px","height":"1..32768 px","dpi":"uint32, 0 unknown",
                   "selected_id":"existing id","last_layer_id":"id >= all issued ids",
                   "layers":"1..256 Layer, unique ids, bottom first, implicit white paper"},
        "Binding":{"hostOnly":true,"directory":"approved private directory","document":"fresh id",
                   "project_id":"id or 0 for Read discovery","access":["Read","Create","Replace"],"byte_limit":"limit"},
        "Session":{"hostOnly":true,"lifetime":"one open, serialized, release on destruction"},
        "Snapshot":{"hostOnly":true,"fields":["document","revision","layer"],"owner":"capturing Session"},
        "Status":{"document":"id","project_id":"id","access":"Binding.access","saved":"revision?",
                  "recovery":"revision?","saved_error":"Error","recovery_error":"Error",
                  "recovery_pending":"bool","detached":"bool","uncertain":"bool"},
        "Progress":{"hostOnly":true,"default":null,"unit":"byte","cancel":["Writing","Verified"],"notify":["Replaced"]}
      },
      "errors":{
        "retry":["Busy","Cancelled","OutOfMemory","NoSpace","Io"],
        "reopen":["Stale","RecoveryPending","Uncertain","Missing"],
        "fixInput":["InvalidRequest","InvalidCanvas","InvalidProjectId","InvalidLayer","InvalidName","LimitExceeded"],
        "stop":["Denied","Unsupported","BadMagic","UnsupportedVersion","Truncated","TrailingData","ChecksumMismatch"]
      },
      "recovery_ja":"競合時は開き直し、候補を確認。置換後の同期不明時は再読込まで再送を止める。破損時は正常な方から別の許可先に複製。"
    })json";
}

namespace {
template<class Arg, auto Run>
constexpr Operation entry(std::string_view id, std::string_view purpose,
                          std::string_view schema, bool available = true) {
    return {id, 1, purpose, schema, available, [](Arguments args) noexcept {
        if (auto* input = std::get_if<Arg>(&args)) return Run(*input);
        return Error::InvalidRequest;
    }};
}

template<Source source>
Error start(Open& arg) noexcept { return arg.session.open(arg.binding, source, arg.output); }

template<Destination destination>
Error publish(Publish& arg) noexcept {
    return arg.session.publish(arg.snapshot, destination, arg.progress);
}
} // namespace

std::span<const Operation> operations() noexcept {
    const bool file_support = wire::storage_available();
    static const std::array table{
        entry<Encode, [](Encode& a) { return encode(a.project, a.bytes, a.limit); }>(
            "project.encode", "確定した層をメモリ上のSLPJ第1版に変換する",
            R"({"in":{"project":"Project","limit":"limit"},"out":"bytes","example":{"project":"art"}})"),
        entry<Decode, [](Decode& a) { return decode(a.bytes, a.project, a.limit); }>(
            "project.decode", "全層を検査し独立した原稿に戻す",
            R"({"in":{"bytes":"bytes","limit":"limit"},"out":"Project","example":{"bytes":"encoded"}})"),
        entry<NextLayer, [](NextLayer& a) { a.id = a.project.next_layer_id(); return Error::None; }>(
            "project.next_layer_id", "次に発行できる層IDを調べる。上限なら空",
            R"({"in":{"project":"Project"},"out":"id?","example":{"project":"art"}})"),
        entry<Open, start<Source::Empty>>("project.begin", "正本も候補もない保存先を確保する",
            R"({"in":{"binding":"Binding"},"out":"Session","grant":["Create","Replace"],"example":{"binding":"new"}})", file_support),
        entry<Open, start<Source::Saved>>("project.reopen", "正本を開く。未採用の候補があれば保存を保留する",
            R"({"in":{"binding":"Binding"},"out":["Session","Project"],"grant":["Read","Replace"],"example":{"binding":"saved"}})", file_support),
        entry<Open, start<Source::Recovery>>("project.recover", "候補を別の原稿として開く。正本は変更しない",
            R"({"in":{"binding":"Binding"},"out":["Session","Project"],"grant":["Read","Replace"],"example":{"binding":"resume"}})", file_support),
        entry<Capture, [](Capture& a) {
            return a.session.capture(a.project, a.target, a.drawing, a.structures, a.output);
        }>("project.capture", "離筆後の全層と版を固定する。未対応構造があれば中止する",
           R"({"in":{"session":"Session","project":"Project","document":"id","revision":"revision","layer":"id","drawing":"bool","structures":["Raster"]},"out":"Snapshot","grant":["Create","Replace"],"example":{"session":"writer","project":"art","document":10,"revision":2,"layer":7,"drawing":false,"structures":"Raster"}})", file_support),
        entry<Publish, publish<Destination::Saved>>("project.save", "検査した原稿を正本にする。同版の再送は同じ内容だけ許す",
            R"({"in":{"session":"Session","snapshot":"Snapshot","progress":"Progress"},"out":"Error","writes":"saved","grant":["Create","Replace"],"conflict":"older or diverged","example":{"session":"writer","snapshot":"edit"}})", file_support),
        entry<Publish, publish<Destination::Recovery>>("project.checkpoint", "正本を変えず続きの作業を記録する",
            R"({"in":{"session":"Session","snapshot":"Snapshot","progress":"Progress"},"out":"Error","writes":"recovery","grant":["Create","Replace"],"conflict":"older or diverged","example":{"session":"writer","snapshot":"edit"}})", file_support),
        entry<Inspect, [](Inspect& a) {
            const auto state = a.session.status();
            if (!state.document) return Error::InvalidRequest;
            a.output = state;
            return Error::None;
        }>("project.status", "開いている原稿の保存版、復旧候補、失敗理由を読む",
           R"({"in":{"session":"Session"},"out":"Status","example":{"session":"writer"}})", file_support),
        entry<Dirty, [](Dirty& a) { a.output = a.status.dirty(a.revision); return Error::None; }>(
            "project.dirty", "現在の編集版が未保存か調べる",
            R"({"in":{"status":"Status","revision":"revision"},"out":"bool","example":{"status":"state","revision":2}})"),
        entry<Due, [](Due& a) {
            a.output = checkpoint_due(a.status, a.revision, a.elapsed_ms, a.interval_ms);
            return Error::None;
        }>("project.checkpoint_due", "前回の保存から復旧用の記録時期を判定する。間隔0で無効",
           R"({"in":{"status":"Status","revision":"revision","elapsed_ms":"ms","interval_ms":"ms"},"out":"bool","example":{"status":"state","revision":2,"elapsed_ms":2000,"interval_ms":2000}})")
    };
    return table;
}

Error invoke(std::string_view id, std::uint16_t version, Arguments args) noexcept {
    for (const auto& operation : operations()) {
        if (operation.id != id) continue;
        if (operation.version != version) return Error::UnsupportedVersion;
        return operation.available ? operation.call(args) : Error::Unsupported;
    }
    return Error::Unsupported;
}

} // namespace slopigment::studio::project
