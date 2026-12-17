// SPDX-License-Identifier: Apache-2.0
#include "modules/aiink/module.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <utility>

namespace slopigment::studio::aiink {
namespace {
using Op = Operation;

bool valid_comment(std::string_view text) {
    bool content = false;
    for (std::size_t i = 0; i < text.size();) {
        auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(text[i++]));
        if (code >= 0x80) {
            if (code < 0xc2 || code > 0xf4) return false;
            const unsigned extra = code < 0xe0 ? 1u : code < 0xf0 ? 2u : 3u;
            code &= 0x3fu >> extra;
            for (unsigned j = 0; j < extra; ++j) {
                if (i == text.size()) return false;
                const auto byte = static_cast<unsigned char>(text[i++]);
                if ((byte & 0xc0u) != 0x80u) return false;
                code = (code << 6) | (byte & 0x3fu);
            }
            if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) ||
                (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) return false;
        }
        if (code < 32 || (code >= 127 && code < 160) || code == 0x2028 || code == 0x2029)
            return false;
        if (code != 32 && code != 0xa0 && code != 0x3000) content = true;
    }
    return content;
}

bool inside(Bounds b, int x, int y) {
    return x >= b.left && x < b.right && y >= b.top && y < b.bottom;
}

struct Budget {
    std::size_t points = Limits::points;
    std::size_t stamps = Limits::stamps;
    std::size_t bytes = Limits::text_bytes;
    std::uint64_t pixels = Limits::work_pixels;
};

std::size_t units(const Line& line) {
    return line.samples.empty() ? line.points.size() : line.samples.size();
}

// A trace is one contact, including its release. Ignore other pens' moves
// before testing pressure, but still validate and retain those packets.
bool valid_trace(const Line& line, Bounds region) {
    const auto& trace = line.samples;
    if (!line.points.empty() || trace.size() < 2 || line.tool == Tool::Stamp ||
        trace.front().event != Event::Begin) return false;
    const auto owner = trace.front().pointer;
    const auto& up = trace.back();
    if (!owner || up.pointer != owner || (up.event != Event::End && up.event != Event::Cancel) ||
        up.x || up.y || up.pressure) return false;
    for (std::size_t i = 0; i + 1 < trace.size(); ++i) {
        const auto& p = trace[i];
        if ((i && p.event != Event::Move) || !p.pointer || !inside(region, p.x, p.y) ||
            (p.pressure && (*p.pressure < 0 || *p.pressure > 65535))) return false;
    }
    return true;
}

std::optional<Point> position(const Line& line, std::size_t index) {
    if (line.samples.empty()) return line.points[index];
    const auto& p = line.samples[index];
    if (p.pointer != line.samples.front().pointer || p.event == Event::End ||
        p.event == Event::Cancel) return {};
    // Preserve the actual reading in the recording. Only the rasterizer
    // treats a missing calibrated reading like a zero-pressure break.
    return Point{p.x, p.y, p.pressure.value_or(0)};
}

std::size_t tiles(Bounds b) {
    constexpr int side = 64;
    static_assert(Canvas::tile_bytes() == side * side * sizeof(std::uint16_t));
    if (b.empty()) return 0;
    const int columns = (b.right - 1) / side - b.left / side + 1;
    const int rows = (b.bottom - 1) / side - b.top / side + 1;
    return static_cast<std::size_t>(columns * rows);
}

// Both the bounding box of a whole surface and the sum of its individual
// swept boxes bound the resident tiles. The latter handles distant taps.
struct Footprint {
    Bounds extent{};
    std::size_t swept{};

    void add(Bounds tip, Bounds prior) {
        extent.include(tip);
        tip.include(prior);
        swept += tiles(tip);
    }
};

Status validate_line(const Line& line, Bounds region, int width, int height, Budget& remaining,
                     Footprint& surface) {
    const int r = line.radius;
    if (r < 1 || r > Limits::radius || line.spacing < 0 || line.spacing > r || !units(line))
        return Status::Invalid;
    if (units(line) > remaining.points) return Status::Limit;
    remaining.points -= units(line);
    if (!line.samples.empty() && !valid_trace(line, region)) return Status::Invalid;
    const bool stamp = line.tool == Tool::Stamp;
    if (stamp) {
        if (line.spacing) return Status::Invalid;
        if (units(line) > remaining.stamps) return Status::Limit;
        remaining.stamps -= units(line);
    }
    const int spacing = line.spacing ? line.spacing : std::max(1, r / 4);
    const auto side = static_cast<std::uint64_t>(2 * r + 1);
    bool paints = false;
    Point previous{0, 0, 0};
    Bounds prior{};
    for (std::size_t i = 0; i < units(line); ++i) {
        const auto point = position(line, i);
        if (!point) continue;
        const auto p = *point;
        if (!inside(region, p.x, p.y) || p.pressure < (stamp ? 1 : 0) || p.pressure > 65535)
            return Status::Invalid;
        if (p.pressure) {
            // Interpolated centres stay between endpoints on both axes.
            // Only physical paper edges can clip the brush footprint.
            const Bounds tip{std::max(0, p.x - r), std::max(0, p.y - r),
                             std::min(width, p.x + r + 1), std::min(height, p.y + r + 1)};
            if (tip.left < region.left || tip.top < region.top || tip.right > region.right ||
                tip.bottom > region.bottom) return Status::Invalid;
            surface.add(tip, previous.pressure ? prior : Bounds{});
            prior = tip;
            // Count the endpoint plus a conservative bound on grid stamps,
            // including residual spacing carried over from the previous segment.
            const int travel = previous.pressure ?
                std::abs(p.x - previous.x) + std::abs(p.y - previous.y) : 0;
            const auto stamps = 1u + static_cast<std::uint64_t>((travel + spacing - 1) / spacing);
            const auto cost = stamps * side * side;
            if (cost > remaining.pixels) return Status::Limit;
            remaining.pixels -= cost;
            paints = true;
        }
        if (!stamp) previous = p;
    }
    return paints || !line.samples.empty() ? Status::Ready : Status::Invalid;
}

const Definition* item(const Command& command) {
    Op op;
    if (const auto* line = std::get_if<Line>(&command))
        op = line->tool == Tool::Stamp ? Op::Stamps : line->samples.empty() ? Op::Line : Op::Samples;
    else if (std::holds_alternative<NewLayer>(command)) op = Op::NewLayer;
    else if (std::holds_alternative<SelectLayer>(command)) op = Op::SelectLayer;
    else if (std::holds_alternative<Visibility>(command)) op = Op::Visibility;
    else if (std::holds_alternative<Opacity>(command)) op = Op::Opacity;
    else if (std::holds_alternative<Comment>(command)) op = Op::Comment;
    else return nullptr;
    return &operations()[static_cast<std::size_t>(op)];
}

Status status(Verdict verdict) {
    switch (verdict) {
    case Verdict::Ready: return Status::Ready;
    case Verdict::Busy: return Status::Busy;
    case Verdict::Stale: return Status::Stale;
    default: return Status::Invalid;
    }
}

Status validate(const core::Document& doc, const Scope& scope, const Program& program) {
    if (!scope.request || scope.request != program.request) return Status::Denied;
    if (auto v = check_proposal(scope.target, program.target, false); v != Verdict::Ready)
        return status(v);
    if (auto v = doc.check(scope.target); v != Verdict::Ready) return status(v);
    const int width = doc.layers().width(), height = doc.layers().height();
    const auto region = scope.region.value_or(Bounds{0, 0, width, height});
    if (region.empty() || region.left < 0 || region.top < 0 ||
        region.right > width || region.bottom > height ||
        program.commands.empty()) return Status::Invalid;
    if ((region.right - region.left) * (region.bottom - region.top) > Limits::region_pixels ||
        program.commands.size() > Limits::commands) return Status::Limit;

    const bool draw = scope.access == Access::Draw || scope.access == Access::DrawAndCorrect;
    const bool correct = scope.access == Access::Correct || scope.access == Access::DrawAndCorrect;
    Budget remaining;
    std::array<LayerInfo, Limits::layers> slots{};
    std::array<Footprint, Limits::layers + 1> surfaces{}; // last is the red overlay
    std::size_t count = 1, current = 0;
    for (const auto& command : program.commands) {
        const auto* def = item(command);
        if (!def) return Status::Unsupported;
        auto permission = def->permission;
        if (permission == Permission::ByTool) {
            const auto tool = std::get<Line>(command).tool;
            if (tool == Tool::Red) permission = Permission::Correct;
            else if (tool == Tool::Brush || tool == Tool::Eraser) permission = Permission::Draw;
            else return Status::Unsupported;
        }
        if (!((permission == Permission::Draw && draw) ||
              (permission == Permission::Correct && correct))) return Status::Denied;
        if (const auto* line = std::get_if<Line>(&command)) {
            if (line->tool != Tool::Red && (!slots[current].visible || !slots[current].opacity))
                return Status::Invalid;
            auto& surface = line->tool == Tool::Red ? surfaces.back() : surfaces[current];
            const auto checked = validate_line(*line, region, width, height, remaining, surface);
            if (checked != Status::Ready) return checked;
        } else if (const auto* note = std::get_if<Comment>(&command)) {
            if (note->text.size() > Limits::comment_bytes || note->text.size() > remaining.bytes)
                return Status::Limit;
            if (!inside(region, note->x, note->y) || !valid_comment(note->text))
                return Status::Invalid;
            remaining.bytes -= note->text.size();
        } else if (std::holds_alternative<NewLayer>(command)) {
            if (count == slots.size()) return Status::Limit;
            current = count++;
        } else if (const auto* select = std::get_if<SelectLayer>(&command)) {
            if (select->slot < 1 || static_cast<std::size_t>(select->slot) > count)
                return Status::Invalid;
            current = static_cast<std::size_t>(select->slot - 1);
        } else if (const auto* show = std::get_if<Visibility>(&command)) {
            slots[current].visible = show->visible;
        } else if (const auto* opacity = std::get_if<Opacity>(&command)) {
            if (opacity->value < 0 || opacity->value > 65535) return Status::Invalid;
            slots[current].opacity = static_cast<std::uint16_t>(opacity->value);
        } else return Status::Unsupported;
    }
    std::size_t total = 0;
    for (const auto& surface : surfaces) total += std::min(tiles(surface.extent), surface.swept);
    return total <= Limits::tiles ? Status::Ready : Status::Limit;
}

std::uint16_t scale(std::uint16_t gray, std::uint32_t opacity) {
    return static_cast<std::uint16_t>((gray * opacity + 32767u) / 65535u);
}
} // namespace

Preview::Preview(const Scope& scope, int width, int height)
    : scope_(scope), layers_(width, height), red_(width, height) {}

std::span<const Comment> Preview::comments(Display display) const {
    if (!display.comments) return {};
    return comments_;
}

std::optional<Comparison> Preview::compare(int x, int y, std::uint16_t original, Display display) const {
    if (!inside({0, 0, layers_.width(), layers_.height()}, x, y)) return {};
    const auto ink = static_cast<std::uint16_t>(65535 - layers_.sample_gray(x, y));
    const auto red = red_.alpha(x, y);
    const auto gray = display.ink ? scale(original, 65535u - ink) : original;
    const std::uint16_t cover = display.red ? red : 0;
    const auto remaining = scale(gray, 65535u - cover);
    return Comparison{original, ink, red, {static_cast<std::uint16_t>(remaining + cover),
                                           remaining, remaining}};
}

Verdict Interpreter::start(const core::Document& doc, const Scope& scope, const Program& program) {
    if (phase_ != Phase::Idle) return Verdict::Invalid;
    switch (validate(doc, scope, program)) {
    case Status::Ready: break;
    case Status::Busy: return Verdict::Busy;
    case Status::Stale: return Verdict::Stale;
    default: return Verdict::Invalid;
    }

    initialize(doc, scope, program);
    return Verdict::Ready;
}

void Interpreter::initialize(const core::Document& doc, const Scope& scope, Program program) {
    // The typed path copies only validated input. The decoder transfers ownership.
    Preview empty(scope, doc.layers().width(), doc.layers().height());
    program_.emplace(std::move(program));
    work_.emplace(std::move(empty));
    phase_ = Phase::Running;
}

Verdict Interpreter::check(const core::Document& doc) const {
    if (!program_ || !work_) return Verdict::Invalid;
    if (auto v = doc.check(program_->target); v != Verdict::Ready) return v;
    if (doc.layers().width() != work_->layers_.width() ||
        doc.layers().height() != work_->layers_.height()) return Verdict::Invalid;
    return Verdict::Ready;
}

void Interpreter::step() {
    const auto& command = program_->commands[command_];
    auto& layers = work_->layers_;
    if (const auto* line = std::get_if<Line>(&command)) {
        const auto p = position(*line, point_++);
        // The entire contact was validated before the first step. A recorded
        // Cancel contributes no ink, even across earlier pressure breaks.
        if (p && (line->samples.empty() || line->samples.back().event != Event::Cancel)) {
            const Sample sample{p->x, p->y, static_cast<std::uint16_t>(p->pressure), true};
            if (line->tool == Tool::Stamp) {
                const int r = line->radius;
                layers.selected_canvas().dab(sample, r);
                work_->damage_.include({std::max(0, p->x - r), std::max(0, p->y - r),
                    std::min(layers.width(), p->x + r + 1), std::min(layers.height(), p->y + r + 1)});
            } else {
                if (!stroke_) {
                    auto& surface = line->tool == Tool::Red ? work_->red_ : layers.selected_canvas();
                    stroke_.emplace(surface, Brush{line->radius, line->spacing, line->tool == Tool::Eraser});
                }
                work_->damage_.include(stroke_->append(sample));
            }
        }
        if (point_ < units(*line)) return;
        stroke_.reset();
        point_ = 0;
    } else if (const auto* note = std::get_if<Comment>(&command)) {
        work_->comments_.push_back(*note);
        work_->damage_.include({note->x, note->y, note->x + 1, note->y + 1});
    } else if (std::holds_alternative<NewLayer>(command)) {
        layers.create_layer();
    } else if (const auto* select = std::get_if<SelectLayer>(&command)) {
        layers.select_layer(layers.layer_at(static_cast<std::size_t>(select->slot)).id);
    } else if (const auto* show = std::get_if<Visibility>(&command)) {
        layers.set_visible(layers.selected_id(), show->visible);
    } else {
        layers.set_opacity(layers.selected_id(), std::get<Opacity>(command).value);
    }
    if (++command_ == program_->commands.size()) phase_ = Phase::Complete;
}

Verdict Interpreter::advance(const core::Document& doc, std::size_t steps) {
    if (phase_ == Phase::Paused) return Verdict::Busy;
    if (phase_ != Phase::Running || !steps) return Verdict::Invalid;
    if (auto v = check(doc); v != Verdict::Ready) {
        if (v == Verdict::Busy) phase_ = Phase::Paused;
        else cancel();
        return v;
    }
    try {
        for (std::size_t n = 0; n < steps && phase_ == Phase::Running; ++n) step();
    } catch (...) {
        cancel();
        throw;
    }
    return Verdict::Ready;
}

bool Interpreter::pause() {
    if (phase_ != Phase::Running) return false;
    phase_ = Phase::Paused;
    return true;
}

Verdict Interpreter::resume(const core::Document& doc) {
    if (phase_ != Phase::Paused) return Verdict::Invalid;
    const auto status = check(doc);
    if (status == Verdict::Ready) phase_ = Phase::Running;
    else if (status != Verdict::Busy) cancel();
    return status;
}

void Interpreter::cancel() {
    stroke_.reset();
    work_.reset();
    program_.reset();
    point_ = command_ = 0;
    phase_ = Phase::Cancelled;
}

Verdict Interpreter::replay(const core::Document& doc, std::size_t steps) {
    if (!steps) return Verdict::Invalid;
    if (auto v = restart(doc); v != Verdict::Ready) return v;
    return advance(doc, steps);
}

Verdict Interpreter::restart(const core::Document& doc) {
    if (phase_ != Phase::Complete) return Verdict::Invalid;
    if (auto v = check(doc); v != Verdict::Ready) return v;
    work_.emplace(Preview(work_->scope_, doc.layers().width(), doc.layers().height()));
    command_ = 0;
    phase_ = Phase::Running;
    return Verdict::Ready;
}

const Preview* Interpreter::preview(const core::Document& doc) const {
    return phase_ == Phase::Complete && check(doc) == Verdict::Ready ? &*work_ : nullptr;
}

std::optional<Comparison> Interpreter::compare(const core::Document& doc, int x, int y,
                                                Display display) const {
    const auto* view = preview(doc);
    const auto& layers = doc.layers();
    if (!view || !inside({0, 0, layers.width(), layers.height()}, x, y)) return {};
    return view->compare(x, y, layers.sample_gray(x, y), display);
}

const Program* Interpreter::recording() const {
    return phase_ == Phase::Complete ? &*program_ : nullptr;
}

namespace {
constexpr auto max_id = std::numeric_limits<std::uint64_t>::max();
constexpr Parameter request{"request", "decimal64", 1, max_id, "id"};
constexpr Parameter sequence{"sequence", "decimal64", 1, max_id, "counter"};
constexpr Parameter radius{"radius", "integer", 1, Limits::radius, "document_px"};
constexpr Parameter spacing{"spacing", "integer", 0, Limits::radius, "document_px"};
constexpr Parameter tool_arg{"tool", "brush|eraser|red", 1, 1, "choice"};
constexpr Parameter submit_args[]{
    {"format", "aiink", 1, 1, "literal"}, {"version", "integer", format_version, format_version, "version"},
    request, {"document", "decimal64", 1, max_id, "id"},
    {"revision", "decimal64", 0, max_id, "counter"}, {"layer", "decimal64", 1, max_id, "id"},
    {"commands", "Command[]", 1, Limits::commands, "items"}};
constexpr Parameter line_args[]{tool_arg, radius, spacing, {"points", "Point[]", 1, Limits::points, "items"}};
constexpr Parameter sample_args[]{tool_arg, radius, spacing,
    {"samples", "PenSample[]", 2, Limits::points, "items"}};
constexpr Parameter stamp_args[]{radius, {"stamps", "Stamp[]", 1, Limits::stamps, "items"}};
constexpr Parameter select_args[]{{"slot", "integer", 1, Limits::layers, "slot"}};
constexpr Parameter visibility_args[]{{"visible", "boolean", 0, 1, "flag"}};
constexpr Parameter opacity_args[]{{"opacity", "integer", 0, 65535, "unorm16"}};
constexpr Parameter comment_args[]{
    {"x", "integer", 0, 32767, "document_px"}, {"y", "integer", 0, 32767, "document_px"},
    {"text", "string", 1, Limits::comment_bytes, "utf8_bytes"}};
constexpr Parameter point_fields[]{comment_args[0], comment_args[1],
    {"pressure", "integer", 0, 65535, "unorm16"}};
constexpr Parameter stamp_fields[]{comment_args[0], comment_args[1],
    {"alpha", "integer", 1, 65535, "unorm16"}};
constexpr Parameter pen_fields[]{
    {"pointer", "integer", 1, std::numeric_limits<std::uint32_t>::max(), "local_id"},
    comment_args[0], comment_args[1], {"pressure", "integer|null", 0, 65535, "unorm16"}};
constexpr Parameter up_fields[]{pen_fields[0]};
constexpr SampleFormat formats[]{
    {"PenSample", "begin", pen_fields}, {"PenSample", "move", pen_fields},
    {"PenSample", "end", up_fields}, {"PenSample", "cancel", up_fields},
    {"Point", "", point_fields}, {"Stamp", "", stamp_fields}
};
static_assert(formats[static_cast<std::size_t>(Event::Begin)].tag == "begin" &&
              formats[static_cast<std::size_t>(Event::Move)].tag == "move" &&
              formats[static_cast<std::size_t>(Event::End)].tag == "end" &&
              formats[static_cast<std::size_t>(Event::Cancel)].tag == "cancel");
constexpr Parameter key_args[]{request, sequence};
constexpr Parameter step_args[]{request, sequence, {"steps", "integer", 1, Limits::steps, "units", "1"}};
constexpr Parameter preview_args[]{
    {"side", "integer", 1, Limits::preview_side, "px", "64"},
    {"ink", "boolean", 0, 1, "flag", "true"}, {"red", "boolean", 0, 1, "flag", "true"},
    {"comments", "boolean", 0, 1, "flag", "true"}};

constexpr Outcome statuses[]{
    {Status::Ready, "ready", false, "返された進捗と操作番号を確認する"},
    {Status::Busy, "busy", true, "手描き終了後に進捗を読み直し、保留中なら明示再開する"},
    {Status::Stale, "stale", false, "対象を再取得し、新たな許可と依頼番号で比較し直す"},
    {Status::Invalid, "invalid", false, "対象の編集可否、操作順と必須値を確認する"},
    {Status::UnsupportedVersion, "unsupportedVersion", false, "対応する版を確認する"},
    {Status::Unsupported, "unsupported", false, "操作と対応する入力項目を確認する"},
    {Status::Limit, "limit", false, "件数、範囲、入力長と描画量を減らす"},
    {Status::Denied, "denied", false, "依頼番号と許可内容を確認する"},
    {Status::OutOfOrder, "outOfOrder", true, "進捗から実行済みの位置と現在の操作番号を取得する"},
    {Status::Cancelled, "cancelled", false, "再実行には新しい依頼を用意する"},
    {Status::HistoryLimit, "historyLimit", false, "履歴予算を確認し、描点の範囲を見直す"}
};
constexpr InputSupport inputs[]{
    {"document_px", true, true, true, true}, {"pointer", true, true, true, true},
    {"begin", true, true, true, true}, {"move", true, true, true, true},
    {"end", true, true, true, false}, {"cancel", true, true, true, true},
    {"pressure16", true, true, true, true}, {"missingPressureBreak", true, true, true, true},
    {"tilt", false, false, false, false}, {"rotation", false, false, false, false},
    {"timestamp", false, false, false, false}, {"buttons", false, false, false, false},
    {"rawPressure", false, false, false, false}, {"bridgePressureGap", false, false, false, false},
    {"hover", false, false, false, false}, {"device", false, false, false, false}
};

// The catalog supplies stable IDs for decoding, encoding and host dispatch.
constexpr Definition catalog[]{
    {Op::Line, "aiink.line", "筆・消しゴム・赤線で点列を結ぶ",
     line_args, "Preview",
     R"(["aiink.line","brush",2,1,[[3,4,16000],[10,4,65535]]])", Permission::ByTool},
    {Op::Samples, "aiink.samples", "補正済みのペン接触を再生する",
     sample_args, "Preview",
     R"(["aiink.samples","red",1,0,[["begin",3,3,4,50000],["move",3,6,4,null],["move",3,10,4,50000],["end",3]]])", Permission::ByTool},
    {Op::Stamps, "aiink.stamps", "補間せず円形の描点を順に重ねる",
     stamp_args, "Preview", R"(["aiink.stamps",2,[[3,4,32768],[5,4,55000]]])", Permission::Draw},
    {Op::NewLayer, "aiink.newLayer", "提案の最上部に透明層を作り選択する",
     {}, "Preview", R"(["aiink.newLayer"])", Permission::Draw},
    {Op::SelectLayer, "aiink.selectLayer", "提案内の層を選択する",
     select_args, "Preview", R"(["aiink.selectLayer",1])", Permission::Draw},
    {Op::Visibility, "aiink.visibility", "選択した提案層の表示を変える",
     visibility_args, "Preview", R"(["aiink.visibility",false])", Permission::Draw},
    {Op::Opacity, "aiink.opacity", "選択した提案層の不透明度を変える",
     opacity_args, "Preview", R"(["aiink.opacity",32768])", Permission::Draw},
    {Op::Comment, "aiink.comment", "文書座標に一行の注釈を置く",
     comment_args, "Preview", R"(["aiink.comment",5,4,"線の端"])", Permission::Correct},
    {Op::Submit, "aiink.submit", "許可済みの対象と全命令を検査し受け付ける",
     submit_args, "Status",
     R"(["aiink",1,"17","7","0","1",[["aiink.stamps",2,[[3,4,32768],[5,4,55000]]]]])"},
    {Op::Advance, "aiink.advance", "指定単位数まで進める",
     step_args, "Status", R"(["17","1",1])"},
    {Op::Pause, "aiink.pause", "実行中の案を保留する",
     key_args, "Status", R"(["17","2"])"},
    {Op::Resume, "aiink.resume", "着筆と版を再検査して再開する",
     key_args, "Status", R"(["17","3"])"},
    {Op::Cancel, "aiink.cancel", "この案と記録を破棄する",
     key_args, "Status", R"(["17","4"])"},
    {Op::Replay, "aiink.replay", "完成した記録を空の提案面から再生する",
     step_args, "Status", R"(["17","2",2])"},
    {Op::Progress, "aiink.progress", "対象・進行状況・次の操作番号を読む",
     {}, "Progress", "[]"},
    {Op::Preview, "aiink.preview", "完成した案と原画を範囲内で縮小比較する",
     preview_args, "Thumbnail", "[32,true,true,true]"},
    {Op::Accept, "aiink.accept", "確認した描点を一枚の別層として採用する",
     key_args, "core::Result", R"(["17","4"])", Permission::Approve}
};

static_assert([] {
    for (std::size_t i = 0; i < std::size(catalog); ++i) {
        if (static_cast<std::size_t>(catalog[i].operation) != i) return false;
        if (catalog[i].batch_item() && catalog[i].permission == Permission::Scope) return false;
    }
    return std::size(catalog) == static_cast<std::size_t>(Op::Accept) + 1;
}());

constexpr std::string_view tools[]{"", "brush", "eraser", "red"};

void quote(std::string& out, std::string_view value) {
    out += '"';
    for (char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
}

void number(std::string& out, auto value) {
    out += ',';
    out += std::to_string(value);
}

void encode(std::string& out, const Command& command) {
    out += '[';
    quote(out, item(command)->id);
    if (const auto* line = std::get_if<Line>(&command)) {
        const bool stamp = line->tool == Tool::Stamp;
        if (!stamp) {
            out += ',';
            quote(out, tools[static_cast<std::size_t>(line->tool)]);
        }
        number(out, line->radius);
        if (!stamp) number(out, line->spacing);
        out += ",[";
        for (std::size_t i = 0; i < units(*line); ++i) {
            if (i) out += ',';
            out += '[';
            if (line->samples.empty()) {
                const auto p = line->points[i];
                out += std::to_string(p.x);
                number(out, p.y);
                number(out, p.pressure);
            } else {
                const auto& p = line->samples[i];
                quote(out, formats[static_cast<std::size_t>(p.event)].tag);
                number(out, p.pointer);
                if (p.event == Event::Begin || p.event == Event::Move) {
                    number(out, p.x);
                    number(out, p.y);
                    if (p.pressure) number(out, *p.pressure);
                    else out += ",null";
                }
            }
            out += ']';
        }
        out += ']';
    } else if (const auto* note = std::get_if<Comment>(&command)) {
        number(out, note->x);
        number(out, note->y);
        out += ',';
        quote(out, note->text);
    } else if (const auto* select = std::get_if<SelectLayer>(&command)) {
        number(out, select->slot);
    } else if (const auto* show = std::get_if<Visibility>(&command)) {
        out += show->visible ? ",true" : ",false";
    } else if (const auto* opacity = std::get_if<Opacity>(&command)) {
        number(out, opacity->value);
    }
    out += ']';
}
} // namespace

std::span<const Definition> operations() { return catalog; }
std::span<const SampleFormat> sample_formats() { return formats; }
std::span<const Outcome> outcomes() { return statuses; }
std::span<const InputSupport> input_support() { return inputs; }

Status serialize(const core::Document& doc, const Scope& scope, const Program& program,
                 std::string& output) {
    if (auto result = validate(doc, scope, program); result != Status::Ready) return result;
    std::string wire = R"(["aiink")";
    number(wire, format_version);
    for (auto value : {program.request, program.target.document, program.target.revision,
                       program.target.layer}) {
        wire += ',';
        quote(wire, std::to_string(value));
    }
    wire += ",[";
    for (std::size_t i = 0; i < program.commands.size(); ++i) {
        if (i) wire += ',';
        encode(wire, program.commands[i]);
    }
    wire += "]]";
    if (wire.size() > Limits::wire_bytes) return Status::Limit;
    output = std::move(wire);
    return Status::Ready;
}

namespace {
// A fixed-depth JSON tuple grammar. Never build an unrestricted JSON tree,
// recurse into unknown values, or allocate from a count in the payload.
class Reader {
public:
    explicit Reader(std::string_view input) : input_(input) {}

    Program read() {
        expect('[');
        if (string(16) != "aiink") throw Status::Unsupported;
        comma();
        if (integer() != format_version) throw Status::UnsupportedVersion;
        Program result;
        result.request = identifier();
        result.target = {identifier(), identifier(), identifier()};
        comma();
        expect('[');
        do {
            if (result.commands.size() == Limits::commands) throw Status::Limit;
            expect('[');
            result.commands.push_back(command());
            close();
        } while (take(','));
        expect(']');
        close();
        spaces();
        if (!input_.empty()) throw Status::Invalid;
        return result;
    }

    // The host controls have only scalar arguments. Use their public
    // definitions for arity, types, bounds and optional trailing defaults.
    using Scalars = std::array<std::uint64_t, std::size(preview_args)>;
    Scalars arguments(const Definition& def) {
        Scalars values{};
        if (def.arguments.size() > values.size()) throw Status::Unsupported;
        expect('[');
        bool ended = take(']');
        std::size_t i = 0;
        for (const auto& field : def.arguments) {
            if (ended) {
                if (field.default_json.empty()) throw Status::Invalid;
                values[i] = Reader(field.default_json).scalar(field);
            } else {
                if (i) comma();
                values[i] = scalar(field);
                ended = take(']');
            }
            ++i;
        }
        if (!ended) throw Status::Invalid;
        spaces();
        if (!input_.empty()) throw Status::Invalid;
        return values;
    }

private:
    std::string_view input_;
    std::size_t points_ = Limits::points, text_ = Limits::text_bytes;

    void spaces() {
        while (!input_.empty()) {
            const char c = input_.front();
            if (c != ' ' && c != '\r' && c != '\n' && c != '\t') break;
            input_.remove_prefix(1);
        }
    }
    bool take(char c) {
        spaces();
        if (input_.empty() || input_.front() != c) return false;
        input_.remove_prefix(1);
        return true;
    }
    void expect(char c) { if (!take(c)) throw Status::Invalid; }
    void comma() { expect(','); }
    void close() {
        if (take(',')) throw Status::Unsupported; // No unrecognized axes or options.
        expect(']');
    }
    bool literal(std::string_view word) {
        spaces();
        if (!input_.starts_with(word)) return false;
        input_.remove_prefix(word.size());
        return true;
    }
    char byte() {
        if (input_.empty()) throw Status::Invalid;
        const char c = input_.front();
        input_.remove_prefix(1);
        return c;
    }
    unsigned hex4() {
        unsigned unit = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = byte();
            unit *= 16;
            if (c >= '0' && c <= '9') unit += static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') unit += static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') unit += static_cast<unsigned>(c - 'A' + 10);
            else throw Status::Invalid;
        }
        return unit;
    }
    void unicode(std::string& value) {
        auto cp = hex4();
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (byte() != '\\' || byte() != 'u') throw Status::Invalid;
            const auto low = hex4();
            if (low < 0xdc00 || low > 0xdfff) throw Status::Invalid;
            cp = 0x10000 + 1024 * (cp - 0xd800) + low - 0xdc00;
        } else if (cp >= 0xdc00 && cp <= 0xdfff) throw Status::Invalid;
        if (cp < 0x80) {
            value += static_cast<char>(cp);
            return;
        }
        const unsigned extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
        const unsigned lead = extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0;
        value += static_cast<char>(lead | (cp >> (extra * 6)));
        for (unsigned i = extra; i; --i)
            value += static_cast<char>(0x80 | ((cp >> ((i - 1) * 6)) & 63u));
    }
    std::string string(std::size_t limit) {
        expect('"');
        std::string value;
        for (;;) {
            auto c = byte();
            if (c == '"') return value;
            if (static_cast<unsigned char>(c) < 32) throw Status::Invalid;
            if (c == '\\') {
                c = byte();
                if (c == 'u') unicode(value);
                else if (c == '"' || c == '\\' || c == '/') value += c;
                else throw Status::Invalid; // includes escaped control characters
            } else value += c;
            if (value.size() > limit) throw Status::Limit;
        }
    }

    std::uint64_t digits() {
        if (input_.empty()) throw Status::Invalid;
        std::uint64_t value{};
        const auto* start = input_.data();
        const auto [end, error] = std::from_chars(start, start + input_.size(), value);
        if (error != std::errc{} || (end - start > 1 && *start == '0')) throw Status::Invalid;
        input_.remove_prefix(static_cast<std::size_t>(end - start));
        return value;
    }
    std::uint64_t decimal() {
        expect('"');
        const auto value = digits();
        if (byte() != '"') throw Status::Invalid;
        return value;
    }
    std::uint64_t identifier() { comma(); return decimal(); }
    bool boolean() {
        if (literal("true")) return true;
        if (literal("false")) return false;
        throw Status::Invalid;
    }
    std::uint64_t scalar(const Parameter& field) {
        spaces();
        std::uint64_t value{};
        if (field.type == "decimal64") value = decimal();
        else if (field.type == "integer") value = digits();
        else if (field.type == "boolean") value = boolean();
        else throw Status::Unsupported;
        if (value < field.minimum || value > field.maximum) throw Status::Invalid;
        return value;
    }
    int integer() {
        spaces();
        const auto value = digits();
        if (value > std::numeric_limits<int>::max()) throw Status::Invalid;
        return static_cast<int>(value);
    }
    int next() { comma(); return integer(); }

    PenSample sample() {
        const auto tag = string(32);
        const auto* event = std::ranges::find(formats, tag, &SampleFormat::tag);
        if (event == std::end(formats) || tag.empty()) throw Status::Unsupported;
        PenSample p;
        p.event = static_cast<Event>(event - formats);
        comma();
        spaces();
        const auto pointer = digits();
        if (pointer > std::numeric_limits<std::uint32_t>::max()) throw Status::Invalid;
        p.pointer = static_cast<std::uint32_t>(pointer);
        if (p.event == Event::Begin || p.event == Event::Move) {
            p.x = next();
            p.y = next();
            comma();
            if (!literal("null")) {
                if (take('"') || take('{')) throw Status::Unsupported;
                p.pressure = integer();
            }
        }
        return p;
    }

    Line line(Op op) {
        Line result;
        if (op == Op::Stamps) {
            result.tool = Tool::Stamp;
            result.radius = next();
        } else {
            comma();
            const auto name = string(16);
            const auto* tool = std::ranges::find(tools, name);
            if (tool == std::end(tools) || tool == tools) throw Status::Unsupported;
            result.tool = static_cast<Tool>(tool - tools);
            result.radius = next();
            result.spacing = next();
        }
        comma();
        expect('[');
        do {
            if (!points_) throw Status::Limit;
            --points_;
            expect('[');
            if (op == Op::Samples) result.samples.push_back(sample());
            else result.points.push_back({integer(), next(), next()});
            close();
        } while (take(','));
        expect(']');
        return result;
    }

    Command command() {
        const auto name = string(48);
        const auto* def = std::ranges::find(catalog, name, &Definition::id);
        if (def == std::end(catalog)) throw Status::Unsupported;
        switch (def->operation) {
        case Op::Line:
        case Op::Stamps:
        case Op::Samples: return line(def->operation);
        case Op::NewLayer: return NewLayer{};
        case Op::SelectLayer: return SelectLayer{next()};
        case Op::Visibility:
            comma();
            return Visibility{boolean()};
        case Op::Opacity: return Opacity{next()};
        case Op::Comment: {
            const int x = next(), y = next();
            comma();
            auto value = string(std::min(text_, Limits::comment_bytes));
            text_ -= value.size();
            return Comment{x, y, std::move(value)};
        }
        default: throw Status::Unsupported; // a proposal cannot issue host controls
        }
    }
};
} // namespace

Status deserialize(const core::Document& doc, const Scope& scope, std::string_view wire,
                   Program& output) {
    if (wire.size() > Limits::wire_bytes) return Status::Limit;
    try {
        auto decoded = Reader(wire).read();
        if (auto result = validate(doc, scope, decoded); result != Status::Ready) return result;
        output = std::move(decoded);
        return Status::Ready;
    } catch (Status error) {
        return error;
    }
}

Reply Exchange::dispatch(std::string_view name, int version, std::string_view arguments,
                         core::Document* approved, const Poll& poll) {
    if (version != format_version) return {Status::UnsupportedVersion, progress()};
    if (arguments.size() > Limits::wire_bytes) return {Status::Limit, progress()};
    const auto* def = std::ranges::find(catalog, name, &Definition::id);
    if (def == std::end(catalog) || def->batch_item()) return {Status::Unsupported, progress()};
    const auto op = def->operation;
    if (approved && def->permission != Permission::Approve) return {Status::Denied, progress()};
    if (poll && op != Op::Advance && op != Op::Replay) return {Status::Invalid, progress()};
    if (op == Op::Submit) return {submit(arguments), progress()};
    Reader::Scalars values;
    try {
        values = Reader(arguments).arguments(*def);
    } catch (Status error) {
        return {error, progress()};
    }
    Reply result;
    const Key key{values[0], values[1]};
    if (op == Op::Preview) {
        Thumbnail view;
        result.status = thumbnail(view, static_cast<int>(values[0]),
                                  {values[1] != 0, values[2] != 0, values[3] != 0});
        if (result.status == Status::Ready) result.thumbnail = std::move(view);
    } else if (op == Op::Accept) {
        if (!approved || approved != &doc_) return {Status::Denied, progress()};
        if (key != current_key() || applied_) return {Status::OutOfOrder, progress()};
        if (recording() && !stamp_only_) return {Status::Unsupported, progress()};
        result.edit = accept(*approved, key);
        result.status = result.edit->history_limit_exceeded ? Status::HistoryLimit :
                        status(result.edit->verdict);
    } else if (op != Op::Progress) {
        const auto steps = op == Op::Advance || op == Op::Replay ? static_cast<std::size_t>(values[2]) : 1;
        result.status = control(key, op, steps, poll);
    }
    result.progress = progress();
    return result;
}

Status Exchange::submit(std::string_view wire) {
    if (player_.phase() != Phase::Idle) return Status::OutOfOrder;
    if (auto v = doc_.check(scope_.target); v != Verdict::Ready) return status(v);
    Program program;
    if (auto s = deserialize(doc_, scope_, wire, program); s != Status::Ready) return s;
    std::size_t steps = 0;
    bool stamps = true;
    for (const auto& command : program.commands) {
        const auto* line = std::get_if<Line>(&command);
        steps += line ? units(*line) : 1;
        if (!line || line->tool != Tool::Stamp) stamps = false;
    }
    player_.initialize(doc_, scope_, std::move(program));
    commands_ = player_.program_->commands.size();
    total_ = steps;
    stamp_only_ = stamps;
    ++sequence_;
    return Status::Ready;
}

Progress Exchange::progress() const {
    const auto live = doc_.check(scope_.target);
    return {current_key(), scope_.target, player_.phase(), stopped_,
            player_.completed_commands(), commands_, done_, total_, applied_, stamp_only_,
            reviewed_ && live == Verdict::Ready, live};
}

Status Exchange::run(std::size_t steps, const Poll& poll) {
    // No host event is processed inside a stamp. A queued pen-down can win
    // even before its first calibrated sample reaches the document.
    for (std::size_t i = 0; i < steps && player_.phase() == Phase::Running; ++i) {
        const auto signal = poll ? poll() : Signal::Continue;
        if (signal == Signal::Pause || signal == Signal::Manual) {
            stopped_ = signal;
            (void)player_.pause();
            return Status::Busy;
        }
        if (signal != Signal::Continue) {
            stopped_ = Signal::Cancel;
            player_.cancel();
            done_ = 0;
            return signal == Signal::Cancel ? Status::Cancelled : Status::Invalid;
        }
        const auto v = player_.advance(doc_);
        if (v == Verdict::Busy) stopped_ = Signal::Manual;
        if (v != Verdict::Ready) {
            if (player_.phase() == Phase::Cancelled) done_ = 0;
            return status(v);
        }
        ++done_;
    }
    return Status::Ready;
}

Status Exchange::control(Key key, Operation op, std::size_t steps, const Poll& poll) {
    if (executing_) return Status::Busy;
    if (key != current_key() || !sequence_ || applied_) return Status::OutOfOrder;
    if (player_.phase() == Phase::Cancelled) return Status::Cancelled;
    if (!steps || steps > Limits::steps ||
        ((op != Op::Advance && op != Op::Replay) && (steps != 1 || poll))) return Status::Invalid;
    if (op == Op::Cancel) {
        player_.cancel();
        reviewed_ = false;
        stopped_ = Signal::Cancel;
        done_ = 0;
        return Status::Cancelled;
    }
    if (sequence_ == std::numeric_limits<std::uint64_t>::max()) return Status::Limit;
    switch (op) {
    case Op::Pause:
        if (!player_.pause()) return Status::Invalid;
        stopped_ = Signal::Pause;
        ++sequence_;
        return Status::Ready;
    case Op::Resume: {
        const auto v = player_.resume(doc_);
        if (v == Verdict::Ready) {
            ++sequence_;
            stopped_ = Signal::Continue;
        } else if (player_.phase() == Phase::Cancelled) done_ = 0;
        return status(v);
    }
    case Op::Replay:
        if (auto v = player_.restart(doc_); v != Verdict::Ready) return status(v);
        reviewed_ = false;
        done_ = 0;
        break;
    case Op::Advance:
        if (player_.phase() == Phase::Paused) return Status::Busy;
        if (player_.phase() != Phase::Running) return Status::Invalid;
        break;
    default: return Status::Unsupported;
    }

    ++sequence_;
    executing_ = true;
    try {
        const auto result = run(steps, poll);
        executing_ = false;
        return result;
    } catch (...) {
        executing_ = false;
        player_.cancel();
        done_ = 0;
        throw;
    }
}

void Exchange::preempt() {
    if (applied_ || player_.phase() == Phase::Cancelled || !sequence_) return;
    if (player_.phase() == Phase::Running) (void)player_.pause();
    if (player_.phase() == Phase::Paused) stopped_ = Signal::Manual;
    reviewed_ = false;
    if (sequence_ < max_id) ++sequence_;
}

void Exchange::reviewed(bool visible) {
    if (!stamp_only_ || reviewed_ == visible || applied_) return;
    reviewed_ = visible && sequence_ < max_id;
    if (sequence_ < max_id) ++sequence_;
}

const Preview* Exchange::preview() {
    const auto* view = player_.preview(doc_);
    reviewed(view != nullptr);
    return view;
}

Status Exchange::thumbnail(Thumbnail& output, int side, Display display) {
    if (side < 1 || side > Limits::preview_side) return Status::Invalid;
    if (auto v = doc_.check(scope_.target); v != Verdict::Ready) {
        reviewed(false);
        return status(v);
    }
    const auto* view = player_.preview(doc_);
    if (!view) return player_.phase() == Phase::Cancelled ? Status::Cancelled : Status::Invalid;
    const auto& layers = doc_.layers();
    const auto& source = layers.canvas(scope_.target.layer);
    Thumbnail result;
    const auto box = scope_.region.value_or(Bounds{0, 0, layers.width(), layers.height()});
    result.region = box;
    result.damage = view->damage();
    const int w = box.right - box.left, h = box.bottom - box.top;
    const int longest = std::max(w, h);
    side = std::min(side, longest);
    result.width = std::max(1, (w * side + longest / 2) / longest);
    result.height = std::max(1, (h * side + longest / 2) / longest);
    result.pixels.reserve(static_cast<std::size_t>(result.width * result.height));
    // Only authorized, selected layer pixels. A local host can separately
    // compare against its whole document using Interpreter::compare.
    for (int row = 0; row < result.height; ++row) {
        const int y = box.top + (2 * row + 1) * h / (2 * result.height);
        for (int col = 0; col < result.width; ++col) {
            const int x = box.left + (2 * col + 1) * w / (2 * result.width);
            const auto original = static_cast<std::uint16_t>(65535 - source.alpha(x, y));
            result.pixels.push_back(*view->compare(x, y, original, display));
        }
    }
    const auto notes = view->comments(display);
    result.comments.assign(notes.begin(), notes.end());
    output = std::move(result);
    reviewed(display.ink);
    return Status::Ready;
}

core::Result Exchange::accept(core::Document& doc, Key key) {
    if (executing_) return {Verdict::Busy};
    if (&doc != &doc_ || key != current_key() || applied_ || !recording())
        return {Verdict::Invalid};
    if (auto v = doc.check(scope_.target); v != Verdict::Ready) {
        reviewed(false);
        return {v};
    }
    if (!reviewed_ || !stamp_only_) return {Verdict::Invalid};
    std::vector<core::Dab> dabs;
    for (const auto& command : recording()->commands) {
        const auto* line = std::get_if<Line>(&command);
        // Even annotations and visibility changes must not silently disappear.
        if (!line || line->tool != Tool::Stamp) return {Verdict::Invalid};
        for (const auto& p : line->points) dabs.push_back({p.x, p.y, line->radius, p.pressure});
    }
    const auto region = scope_.region.value_or(Bounds{0, 0, doc.layers().width(), doc.layers().height()});
    const auto candidate = doc.validate_proposal(scope_.target, region, dabs);
    if (!candidate) return {Verdict::Invalid};
    const auto result = doc.accept(*candidate);
    applied_ = result.committed;
    if (applied_) reviewed_ = false;
    return result;
}

} // namespace slopigment::studio::aiink
