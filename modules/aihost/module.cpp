// SPDX-License-Identifier: Apache-2.0
#include "modules/aihost/module.hpp"
#include "modules/core/composite.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace slopigment::studio::aihost {
namespace {
constexpr auto max_dabs = core::Proposal::max_dabs;
constexpr auto max_area = core::Proposal::max_region_pixels;
constexpr std::uint16_t opaque = 65535;

// Count bytes before copying. Reject malformed UTF-8, invisible control
// characters and directional overrides in the confirmation surface.
bool text(std::string_view value, std::size_t limit = 128, bool multiline = false) {
    if (value.size() > limit) return false;
    bool visible = false;
    for (std::size_t i = 0; i < value.size();) {
        const auto first = static_cast<unsigned char>(value[i++]);
        std::uint32_t cp = first;
        if (first >= 0x80) {
            if (first < 0xc2 || first > 0xf4) return false;
            const unsigned n = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
            cp &= 0x7fu >> (n + 1);
            if (value.size() - i < n) return false;
            for (unsigned j = 0; j < n; ++j) {
                const auto next = static_cast<unsigned char>(value[i++]);
                if ((next & 0xc0) != 0x80) return false;
                cp = (cp << 6) | (next & 0x3fu);
            }
            if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000)
                || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
        }
        if (multiline && (cp == '\t' || cp == '\n' || cp == '\r')) continue;
        if (cp < 32 || (cp >= 127 && cp <= 159) || (cp >= 0x2028 && cp <= 0x202e)
            || (cp >= 0x2066 && cp <= 0x2069)) return false;
        if (cp != ' ' && cp != 0x3000 && cp != 0xa0) visible = true;
    }
    return visible;
}

bool allowed(Mode mode, Method method) {
    const bool direct = method == Method::Codex;
    const bool image = method == Method::GptImage || method == Method::ComfyUI;
    switch (mode) {
    case Mode::Consult:
    case Mode::RedPen:
    case Mode::Collaborate: return direct;
    case Mode::Partial:
    case Mode::Redraw: return direct || image;
    case Mode::Generate: return image;
    }
    return false;
}

bool listed(const Route& route, std::span<const Route> catalog) {
    return std::find(catalog.begin(), catalog.end(), route) != catalog.end();
}

bool valid_route(const Route& r) {
    if (!text(r.destination) || !text(r.model) || !text(r.usage, 512)) return false;
    if (r.method == Method::Codex)
        return text(r.effort) && r.workflow.empty() && r.parameters.empty() && r.edges.empty();
    if (!r.effort.empty()) return false;
    const auto valid_pairs = [](const auto& pairs) {
        return pairs.size() <= 64 && std::all_of(pairs.begin(), pairs.end(), [](const auto& p) {
            return text(p.first) && text(p.second);
        });
    };
    if (!valid_pairs(r.parameters) || !valid_pairs(r.edges)) return false;
    return r.method == Method::ComfyUI ? text(r.workflow) : r.workflow.empty() && r.edges.empty();
}

std::size_t area(Bounds b) {
    return static_cast<std::size_t>(b.right - b.left) * static_cast<std::size_t>(b.bottom - b.top);
}

std::size_t index(Bounds b, int x, int y) {
    return static_cast<std::size_t>((y - b.top) * (b.right - b.left) + x - b.left);
}

bool valid_region(const Draft& d, Bounds b, int width, int height) {
    if (b.empty() || b.left < 0 || b.top < 0 || b.right > width || b.bottom > height
        || area(b) > max_area) return false;
    if (d.mode == Mode::Redraw && (b.left || b.top || b.right != width || b.bottom != height))
        return false;
    if (d.mask.empty()) return d.mode != Mode::Partial || d.region.has_value();
    return d.mode == Mode::Partial && d.mask.size() == area(b)
        && std::all_of(d.mask.begin(), d.mask.end(), [](auto m) { return m <= 1; })
        && std::find(d.mask.begin(), d.mask.end(), 1) != d.mask.end();
}
} // namespace

Dispatcher::~Dispatcher() {
    if (key_.id) (void)session_.cancel(key_.id);
}

bool Dispatcher::owns(Key key) const {
    return key.id && key == key_ && session_.proposals().scope(key.id);
}

std::optional<Key> Dispatcher::prepare(const Draft& d, std::span<const Route> available) {
    if (key_.id || (d.client != Client::Gui && d.client != Client::Cli && d.client != Client::Mcp)
        || !allowed(d.mode, d.route.method) || !text(d.prompt, 8192, true)
        || !valid_route(d.route) || !listed(d.route, available)) return {};

    const auto& doc = session_.document();
    const auto& layers = doc.layers();
    auto region = d.region;
    if (!region && d.mode != Mode::Consult) region = Bounds{0, 0, layers.width(), layers.height()};
    if (region) {
        if (doc.check(d.target) != Verdict::Ready
            || !valid_region(d, *region, layers.width(), layers.height())) return {};
    } else if (!d.mask.empty()) return {};

    // Freeze the effective selection before S3 allocates an ID. A failed
    // allocation cannot leave an unaddressable prepared request.
    Draft frozen = d;
    frozen.region = region;
    const auto kind = d.mode == Mode::Consult ? integration::Kind::Advice : integration::Kind::Edit;
    const auto id = session_.prepare({d.target, kind, d.route.destination, d.route.model, region});
    if (!id) return {};
    static_assert(std::is_nothrow_move_assignable_v<Draft>);
    draft_ = std::move(frozen);
    key_ = {id, d.target, d.client, d.mode, d.route.method};
    phase_ = Phase::Prepared;
    percent_ = 0;
    sequence_ = 0;
    return key_;
}

const Draft* Dispatcher::confirmation(Key key) const {
    return owns(key) ? &draft_ : nullptr;
}

std::optional<Outbound> Dispatcher::dispatch(Key key, integration::Consent consent,
                                              std::span<const Route> available) {
    if (!owns(key) || phase_ != Phase::Prepared || consent != integration::Consent::Granted
        || !listed(draft_.route, available) || session_.status() != Verdict::Ready
        || (draft_.region && session_.document().check(key.target) != Verdict::Ready)) return {};
    Outbound out{key, draft_, {}};
    auto request = session_.dispatch(key.id, consent);
    if (!request) return {};
    static_assert(std::is_nothrow_move_constructible_v<Outbound>);
    out.alpha = std::move(request->alpha);
    for (std::size_t i = 0; i < draft_.mask.size(); ++i)
        if (!draft_.mask[i]) out.alpha[i] = 0;
    phase_ = Phase::Running;
    return out;
}

bool Dispatcher::progress(Key key, int value) {
    if (!owns(key) || phase_ != Phase::Running || value <= percent_ || value > 100) return false;
    percent_ = value;
    return true;
}

bool Dispatcher::pause(Key key, bool paused) {
    if (!owns(key) || key.mode != Mode::Collaborate
        || phase_ != (paused ? Phase::Running : Phase::Paused)) return false;
    phase_ = paused ? Phase::Paused : Phase::Running;
    return true;
}

namespace {
bool inside(Bounds b, int x, int y) {
    return x >= b.left && x < b.right && y >= b.top && y < b.bottom;
}

// Expand a line at unit intervals along its longer axis. Validate endpoints
// before subtraction. Session checks the entire footprint of the resulting ink.
bool line_edit(const RedPen& pen, Bounds b, integration::Edit& edit) {
    if (!text(pen.comment, 4096, true) || pen.line.size() < 2 || pen.line.size() > max_dabs)
        return false;
    Point p = pen.line.front();
    if (!inside(b, p.x, p.y)) return false;
    edit.dabs.push_back({p.x, p.y, 1, opaque});
    for (Point q : pen.line) {
        if (!inside(b, q.x, q.y)) return false;
        const int steps = std::max(std::abs(q.x - p.x), std::abs(q.y - p.y));
        if (static_cast<std::size_t>(steps) > max_dabs - edit.dabs.size()) return false;
        for (int step = 1; step <= steps; ++step) {
            const auto at = [=](int a, int z) {
                return ((steps - step) * a + step * z + steps / 2) / steps;
            };
            edit.dabs.push_back({at(p.x, q.x), at(p.y, q.y), 1, opaque});
        }
        p = q;
    }
    return edit.dabs.size() > 1;
}

bool permits(const Draft& d, core::Dab dab, int width, int height, int& remaining) {
    const auto b = *d.region;
    const auto [x, y, r, alpha] = dab;
    if (!inside(b, x, y) || r < 1 || r > Canvas::max_radius || alpha < 1 || alpha > opaque)
        return false;
    remaining -= (2 * r + 1) * (2 * r + 1);
    if (remaining < 0 || (b.left && x - r < b.left) || (b.top && y - r < b.top)
        || (b.right < width && x + r >= b.right) || (b.bottom < height && y + r >= b.bottom))
        return false;
    if (d.mask.empty()) return true;
    // Walk the two halves of the disk together. The span only shrinks.
    // Check contiguous mask bytes instead of rebuilding the circle per pixel
    // while a pen may be waiting for the next event.
    int dx = r;
    for (int dy = 0; dy <= r; ++dy) {
        while (dx * dx + dy * dy > r * r) --dx;
        const int left = std::max(0, x - dx), right = std::min(width - 1, x + dx);
        const auto blocked = [&](int row) {
            const auto* start = d.mask.data() + index(b, left, row);
            return std::memchr(start, 0, static_cast<std::size_t>(right - left + 1)) != nullptr;
        };
        if ((y - dy >= 0 && blocked(y - dy)) || (dy && y + dy < height && blocked(y + dy)))
            return false;
    }
    return true;
}

bool erase(integration::Edit& edit, core::Dab eraser) {
    if (eraser.alpha != opaque) return false;
    // A partially erased stamp has no exact representation in S3. Do not
    // approximate it or paint white over any of the underlying layers.
    const auto square = [](int n) { return std::int64_t(n) * n; };
    bool partial = false;
    const auto removed = std::erase_if(edit.dabs, [&](integration::Dab dab) {
        const auto distance = square(eraser.x - dab.x) + square(eraser.y - dab.y);
        if (eraser.radius >= dab.radius && distance <= square(eraser.radius - dab.radius))
            return true;
        if (distance <= square(eraser.radius + dab.radius)) partial = true;
        return false;
    });
    return removed && !partial;
}

bool drawing_edit(const Drawing& plan, const Draft& d, const LayerModel& layers,
                  integration::Edit& edit) {
    const auto& ops = plan.operations;
    const bool collaborate = d.mode == Mode::Collaborate;
    const std::size_t first = collaborate ? 1 : 0;
    if (ops.size() <= first || ops.size() - first > max_dabs) return false;
    if (collaborate) {
        const auto& op = ops.front();
        const auto& dab = op.dab;
        if (op.tool != Tool::NewLayer || dab.x || dab.y || dab.radius || dab.alpha) return false;
    }
    int remaining = core::Proposal::max_pixels;
    for (std::size_t i = first; i < ops.size(); ++i) {
        const auto& op = ops[i];
        const auto dab = op.dab;
        if (!permits(d, dab, layers.width(), layers.height(), remaining)) return false;
        if (op.tool == Tool::Brush)
            edit.dabs.push_back({dab.x, dab.y, dab.radius, static_cast<std::uint16_t>(dab.alpha)});
        else if (!collaborate || op.tool != Tool::Erase || !erase(edit, dab)) return false;
    }
    return !edit.dabs.empty();
}
} // namespace

bool Dispatcher::receive(Key key, Reply&& reply) {
    if (!owns(key) || phase_ != Phase::Running || session_.document().target() != key.target)
        return false;
    if (key.mode == Mode::Consult) {
        auto* answer = std::get_if<integration::Advice>(&reply);
        if (!answer || !text(answer->text, 4096, true)) return false;
        // S3 accepts single-line notices. Keep the complete answer for Results.
        auto notice = *answer;
        for (char& c : notice.text)
            if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (!session_.receive(key.id, key.target, std::move(notice))) return false;
        reply_text_ = std::move(answer->text);
    } else if (key.method != Method::Codex || key.mode == Mode::Redraw) {
        auto* plane = std::get_if<Replacement>(&reply);
        const auto b = *draft_.region;
        if (!plane || plane->width != b.right - b.left || plane->height != b.bottom - b.top
            || plane->pixels.size() != area(b)) return false;
        // Transfer ownership only. No full-plane scan or rendering on arrival.
        // S3 has no raster-replacement result. Leave its request pending until
        // the local review is dismissed instead of inventing a placeholder dab.
        replacement_.emplace(std::move(*plane));
    } else {
        integration::Edit edit;
        auto* pen = std::get_if<RedPen>(&reply);
        if (key.mode == Mode::RedPen) {
            if (!pen || !line_edit(*pen, *draft_.region, edit)) return false;
        } else {
            const auto* plan = std::get_if<Drawing>(&reply);
            if (!plan || !drawing_edit(*plan, draft_, session_.document().layers(), edit)) return false;
        }
        if (!session_.receive(key.id, key.target, std::move(edit))) return false;
        if (pen) reply_text_ = std::move(pen->comment);
    }
    percent_ = 100;
    phase_ = Phase::Received;
    return true;
}

namespace {
Pixel gray(std::uint16_t value) { return {value, value, value}; }

Pixel manuscript(const LayerModel& layers, int x, int y, const Canvas* suggestion = nullptr) {
    auto pixel = core::paper_pixel(layers, x, y);
    if (suggestion) pixel = color::source_over({0, 0, 0, suggestion->alpha(x,y)}, pixel);
    return {pixel.r, pixel.g, pixel.b, pixel.a};
}

Pixel straight(color::Rgba16 p) {
    const auto channel = [a=p.a](unsigned v) {
        return static_cast<std::uint16_t>(a ? (v * 65535u + a / 2u) / a : 0);
    };
    return {channel(p.r), channel(p.g), channel(p.b), p.a};
}

Pixel difference(Pixel, Pixel);

bool replacement_view(Review& out, View view, const core::LayerPixels& source,
                      const Replacement& plane, const Draft& draft) {
    const auto b = out.region;
    const auto& mask = draft.mask;
    int changed = 0;
    bool edited_ink = false;
    for (int y = b.top; y < b.bottom; ++y) {
        for (int x = b.left; x < b.right; ++x) {
            const auto i = index(b, x, y);
            const auto before = straight(source.pixel(x, y));
            const Pixel after = mask.empty() || mask[i] ? plane.pixels[i] : before;
            if (before.a != after.a || (after.a && before != after)) {
                ++changed;
                if (before.a) edited_ink = true;
            }
            out.pixels[i] = view == View::Original ? before : view == View::Proposal ? after
                                                    : difference(before, after);
        }
    }
    // A full-sized buffer alone can hide an unchanged copy or a single added
    // pixel. This rejects those two cases without scoring the artistic result.
    return draft.mode != Mode::Redraw || edited_ink || changed > 1;
}

void overlay_view(Review& out, View view, const integration::Session& session, Key key) {
    const auto b = out.region;
    const auto id = view == View::Original ? 0 : key.id;
    const auto& layers = session.document().layers();
    if (layers.has_color()) {
        const auto* overlay = id ? session.preview_ink(id) : nullptr;
        for (int y = b.top; y < b.bottom; ++y) {
            for (int x = b.left; x < b.right; ++x) {
                auto pixel = manuscript(layers, x, y, overlay);
                if (view == View::Difference) {
                    pixel = difference(manuscript(layers, x, y), pixel);
                    pixel.a = opaque;
                }
                out.pixels[index(b, x, y)] = pixel;
            }
        }
    } else {
        std::vector<std::uint16_t> buffer(area(b));
        const rendering::Gray16View surface{b, buffer, static_cast<std::size_t>(b.right - b.left)};
        (void)session.render(surface, b, b, id);
        std::transform(buffer.begin(), buffer.end(), out.pixels.begin(), gray);
        if (view == View::Difference) {
            (void)session.render(surface, b, b);
            for (std::size_t i = 0; i < buffer.size(); ++i)
                out.pixels[i] = gray(static_cast<std::uint16_t>(std::abs(buffer[i] - out.pixels[i].r)));
        }
    }
    if (key.mode != Mode::RedPen || view == View::Original || view == View::MonochromeLine) return;
    // A red correction must also be visible over black ink. Use the validated
    // radius-one footprint even where the gray composite was already black.
    const auto& edit = std::get<integration::Edit>(*session.proposals().result(id));
    for (auto dab : edit.dabs) {
        for (int y = dab.y - 1; y <= dab.y + 1; ++y) {
            for (int x = dab.x - 1; x <= dab.x + 1; ++x) {
                if ((x != dab.x && y != dab.y) || !inside(b, x, y)) continue;
                auto& pixel = out.pixels[index(b, x, y)];
                if (view == View::Proposal) pixel = {opaque, 0, 0};
                else pixel.r = static_cast<std::uint16_t>(opaque - pixel.g);
            }
        }
    }
}
} // namespace

std::optional<Review> Dispatcher::review(Key key, View view, bool comments) {
    if (!owns(key) || (phase_ != Phase::Received && phase_ != Phase::Reviewed)) return {};
    can_accept_ = false;
    if (session_.status() != Verdict::Ready
        || (view != View::Original && view != View::Proposal && view != View::Difference
            && !(key.mode == Mode::RedPen && view == View::MonochromeLine))) return {};
    Review out;
    out.approval.key = key;
    if (key.mode == Mode::Consult) {
        if (view != View::Proposal || !session_.preview(key.id)) return {};
        out.text = reply_text_;
    } else {
        out.region = *draft_.region;
        out.pixels.resize(area(out.region));
        if (replacement_) {
            out.content = Content::Replacement;
            const auto source = session_.document().layer_pixels(key.target.layer);
            if (!replacement_view(out, view, source, *replacement_, draft_)) {
                if (session_.cancel(key.id)) finish(Phase::Failed);
                return {};
            }
        } else {
            if (view != View::Original && !session_.preview(key.id)) return {};
            const bool pen = key.mode == Mode::RedPen;
            out.content = pen ? Content::RedPen : Content::Overlay;
            if (pen && comments && view != View::MonochromeLine) out.text = reply_text_;
            overlay_view(out, view, session_, key);
            if (pen ? view == View::MonochromeLine : view == View::Proposal) {
                if (sequence_ == std::numeric_limits<std::uint64_t>::max()) return {};
                out.approval.review = ++sequence_;
            }
        }
    }
    can_accept_ = bool(out.approval);
    phase_ = Phase::Reviewed;
    return out;
}

bool Dispatcher::hide_review(Key key) {
    if (!owns(key) || phase_ != Phase::Reviewed) return false;
    can_accept_ = false;
    phase_ = Phase::Received;
    return true;
}

core::Result Dispatcher::accept(Approval approval) {
    const auto key = approval.key;
    if (!owns(key)) return {Verdict::Invalid};
    const auto live = session_.status();
    if (live != Verdict::Ready) return {live};
    if (phase_ != Phase::Reviewed || !can_accept_ || approval.review != sequence_)
        return {Verdict::Invalid};
    // S3 also expires its review when a pen touches down, including a dry
    // or cancelled contact which leaves Target unchanged.
    can_accept_ = false;
    auto result = session_.accept(key.id);
    if (result.committed) finish(Phase::Applied);
    return result;
}

void Dispatcher::finish(Phase phase) {
    phase_ = phase;
    if (phase != Phase::Applied) percent_ = 0;
    key_ = {};
    draft_ = {};
    replacement_.reset();
    reply_text_.clear();
    can_accept_ = false;
}

bool Dispatcher::reject(Key key) {
    if (!owns(key) || (phase_ != Phase::Received && phase_ != Phase::Reviewed)) return false;
    if (!(replacement_ ? session_.cancel(key.id) : session_.reject(key.id))) return false;
    finish(Phase::Rejected);
    return true;
}

bool Dispatcher::fail(Key key) {
    if (!owns(key) || (phase_ != Phase::Running && phase_ != Phase::Paused)
        || !session_.cancel(key.id)) return false;
    finish(Phase::Failed);
    return true;
}

bool Dispatcher::cancel(Key key) {
    if (!owns(key) || !session_.cancel(key.id)) return false;
    finish(Phase::Cancelled);
    return true;
}

namespace {
namespace ap = aiprompt;
namespace provider = aiprovider;
namespace ink = aiink;
namespace edit = aiedit;
using Op = CommandId;
using Id = RequestId;
constexpr auto max_document = edit::Limits{}.max_pixels;
constexpr auto max_steps = ink::Limits::commands + ink::Limits::points;

template<class T, std::size_t I = 0>
consteval std::size_t argument_index() {
    if constexpr (std::is_same_v<T, std::variant_alternative_t<I, Arguments>>) return I;
    else return argument_index<T, I + 1>();
}

template<class T = std::monostate>
constexpr OperationInfo op(Op id, std::string_view name, std::string_view description, Right right,
                           std::string_view schema = "empty", std::string_view example = "{}",
                           std::string_view result = "status") {
    return {id, name, description, right, right != Right::Read,
            argument_index<T>(), schema, result, example};
}

constexpr auto job_example = R"({"request":1})";
constexpr auto step_example = R"({"request":1,"steps":8})";
constexpr std::array registry{
    op<Paper>(Op::New, "document.new", "白紙を開く。既存の原稿は置き換えない", Right::Edit,
              "paper", R"({"width":32,"height":24})"),
    op(Op::Inspect, "document.inspect", "対象、層順、履歴と依頼の状態を読む", Right::Read, "empty", "{}", "layers"),
    op<Thumbnail>(Op::Preview, "document.preview", "原稿の合成又は作業文書の選択層を読む", Right::Read,
                  "thumbnail", R"({"stride":2})", "pixels"),
    op(Op::NewLayer, "layer.new", "原稿の最上段に透明層を作り選択する", Right::Edit),
    op<LayerChoice>(Op::Select, "layer.select", "層IDで選択を替える", Right::Edit, "layer", R"({"layer":1})"),
    op<LayerFlag>(Op::Lock, "layer.lock", "選択層への描画を保護する、又は保護を解除する", Right::Edit,
                  "flag", R"({"value":true})"),
    op<LayerFlag>(Op::Visible, "layer.visible", "原稿の選択層の表示を切り替える", Right::Edit,
                  "flag", R"({"value":false})"),
    op<LayerOpacity>(Op::Opacity, "layer.opacity", "原稿の選択層の不透明度を設定する", Right::Edit,
                     "opacity", R"({"value":32768})"),
    op<StrokeBatch>(Op::Stroke, "ink.stroke", "補正済みの一筆を描く。0圧で線を切り、作業文書では色も選べる", Right::Edit,
             "stroke", R"({"radius":2,"points":[{"x":4,"y":4,"pressure":32000},{"x":18,"y":9,"pressure":65535}]})"),
    op(Op::Undo, "history.undo", "指定文書の直前の編集を戻す", Right::Edit),
    op(Op::Redo, "history.redo", "指定文書で戻した編集を再適用する", Right::Edit),
    op<Patch>(Op::Patch, "copy.patch", "採用後の作業文書の選択層を範囲指定で再編集する", Right::Edit,
              "patch", R"({"region":[1,1,2,2],"raster":{"width":1,"height":1,"pixels":[[10,20,30,255]]}})"),
    op(Op::Catalog, "ai.catalog", "接続済みの公開設定、モデル、推論強度、工程を調べる", Right::Read,
       "empty", "{}", "catalog"),
    op<Instruction>(Op::Prepare, "ai.prepare", "指示、範囲、宛先と利用枠を確認用に固定する", Right::Propose,
             "instruction", R"({"text":"左右の余白はどう見えますか","mode":"Consult","path":"CodexDirect","model":"pen","effort":"low","context":{"scope":"TextOnly"}})",
             "confirmation"),
    op<Send>(Op::Send, "ai.send", "確認済みの依頼だけを一回送る", Right::Send,
             "send", R"({"request":1,"catalog_revision":1,"usage":"NoCharge","send":true})"),
    op<LocalPlan>(Op::Direct, "ai.direct", "通信せず、筆・消去・層の操作列を提案する", Right::Propose,
             "plan", R"({"commands":[{"type":"Brush","points":[{"x":4,"y":5,"pressure":40000}]}]})"),
    op<Overlay>(Op::Overlay, "ai.overlay", "通信せず、原稿に重ねる別層を円形の打点列で提案する", Right::Propose,
             "overlay", R"({"drawing":{"operations":[{"tool":"NewLayer"},{"tool":"Brush","dab":{"x":8,"y":5,"radius":2,"alpha":45000}}]}})"),
    op<Step>(Op::Advance, "ai.advance", "受領した応答を検査し、指定量まで提案を進める", Right::Propose,
             "step", step_example),
    op<Step>(Op::Replay, "ai.replay", "比較前の操作列を空の提案面から再生する", Right::Propose, "step", step_example),
    op<Job>(Op::Pause, "ai.pause", "共同制作の受領又は操作列の処理を一時停止する", Right::Propose, "job", job_example),
    op<Job>(Op::Resume, "ai.resume", "同じ依頼を再投入せずに再開する", Right::Propose, "job", job_example),
    op<Compare>(Op::Compare, "ai.compare", "原画・案・差分を比較する。注記は別に切替可能", Right::Propose,
                "compare", R"({"request":1,"view":"Proposal","comments":true})", "comparison"),
    op<Job>(Op::Hide, "ai.hide", "比較を閉じて採用番号を無効にする", Right::Propose, "job", job_example),
    op<Adopt>(Op::Accept, "ai.accept", "最後に等倍で比較した案を指定先の別層に採用する", Right::Adopt,
              "adopt", R"({"request":1,"review":1,"destination":"WorkingCopy"})"),
    op<Job>(Op::Reject, "ai.reject", "受領した案を捨てる", Right::Propose, "job", job_example),
    op<Job>(Op::Cancel, "ai.cancel", "自分の依頼だけを中止する", Right::Propose, "job", job_example)
};

static_assert([] {
    for (const auto& item : registry) {
        if (item.name.empty() || item.example.empty() || item.description.empty() ||
            std::ranges::count(registry, item.name, &OperationInfo::name) != 1 ||
            std::ranges::count(registry, item.id, &OperationInfo::id) != 1) return false;
    }
    return true;
}());

constexpr std::array problems{
    Problem{"ok", "", false},
    Problem{"unknown_operation", "対応する操作名を一覧から選ぶ", false},
    Problem{"unsupported", "版、経路又は未対応入力を見直す", false},
    Problem{"invalid", "引数と範囲を直す", false},
    Problem{"denied", "対象と権限を確認し、未実行なら同じ要求で再試行する", true},
    Problem{"busy", "離筆又は現在の処理の完了後に状態を再確認する", true},
    Problem{"stale", "対象を読み直して旧案を破棄し、新しい版で依頼する", true},
    Problem{"sequence", "直前の受付番号と結果を照会し、同じ編集を新番号で送らない", false},
    Problem{"wrong_job", "依頼番号と対象を照合する", false},
    Problem{"wrong_phase", "進捗を確認し、必要なら再比較する", true},
    Problem{"provider", "失敗理由と受理状態を確認し、再依頼は新しい確認から始める", true},
    Problem{"uncertain", "旧依頼の受理又は停止を照合するまで送信しない", false},
    Problem{"limit", "面積、操作数又は履歴の予算を見直す", true},
    Problem{"no_change", "案に変更がない。範囲や内容を見直す", false}
};

Error translate(Verdict v) {
    switch (v) {
    case Verdict::Ready: return Error::None;
    case Verdict::Stale: return Error::Stale;
    case Verdict::Busy: return Error::Busy;
    default: return Error::Invalid;
    }
}

Error translate(core::Result r, Outcome& out) {
    out.damage = r.damage;
    return r.history_limit_exceeded ? Error::Limit : translate(r.verdict);
}

bool extent(Bounds b, int w, int h) {
    return !b.empty() && b.left >= 0 && b.top >= 0 && b.right <= w && b.bottom <= h;
}

bool geometry(const Raster& r, Bounds b) {
    return r.width == b.right - b.left && r.height == b.bottom - b.top && r.pixels.size() == area(b);
}

Pixel expand(edit::Rgba8 p) {
    const auto channel = [](unsigned v) { return static_cast<std::uint16_t>(v * 257u); };
    return {channel(p.r), channel(p.g), channel(p.b), channel(p.a)};
}

Pixel difference(Pixel a, Pixel b) {
    const auto delta = [](int u, int v) { return static_cast<std::uint16_t>(std::abs(u - v)); };
    return {delta(a.r, b.r), delta(a.g, b.g), delta(a.b, b.b), delta(a.a, b.a)};
}

template<class SamplePixel>
Error sample_view(Outcome& out, Bounds region, int stride, SamplePixel pixel) {
    if (stride < 1 || stride > 32768) return Error::Invalid;
    out.region = region;
    out.width = (region.right - region.left + stride - 1) / stride;
    out.height = (region.bottom - region.top + stride - 1) / stride;
    const auto count = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height);
    if (count > max_area) return Error::Limit;
    out.pixels.reserve(count);
    for (int y = region.top; y < region.bottom; y += stride)
        for (int x = region.left; x < region.right; x += stride)
            out.pixels.push_back(pixel(x, y));
    return Error::None;
}

ap::Path path(provider::Provider p) {
    switch (p) {
    case provider::Provider::CodexCLI: return ap::Path::CodexDirect;
    case provider::Provider::GPTImage: return ap::Path::GptImage;
    case provider::Provider::ComfyUI: return ap::Path::ComfyUI;
    default: return ap::Path::Unselected;
    }
}

provider::Provider route(ap::Path p) {
    switch (p) {
    case ap::Path::CodexDirect: return provider::Provider::CodexCLI;
    case ap::Path::GptImage: return provider::Provider::GPTImage;
    case ap::Path::ComfyUI: return provider::Provider::ComfyUI;
    default: return provider::Provider::None;
    }
}

provider::Mode purpose(ap::Mode m) {
    switch (m) {
    case ap::Mode::Consult: return provider::Mode::Advice;
    case ap::Mode::Redline: return provider::Mode::Annotation;
    case ap::Mode::Generate: return provider::Mode::Generate;
    default: return provider::Mode::Edit;
    }
}

ap::Catalog offers(const provider::Endpoint& e, std::uint64_t revision) {
    ap::Catalog result{e.destination, revision, {}};
    for (const auto& model : e.models) {
        const auto p = path(model.provider);
        if (p == ap::Path::Unselected || (p == ap::Path::GptImage &&
            e.image_tool != provider::Availability::Available)) continue;
        const auto usage = model.usage == provider::Usage::Unmetered ? ap::Usage::NoCharge
            : model.usage == provider::Usage::Quota ? ap::Usage::Quota : ap::Usage::Unknown;
        if (usage == ap::Usage::Unknown) continue;
        const auto add = [&](std::string workflow) {
            if (result.models.size() > 512) return; // catalog validation refuses the 513th
            result.models.push_back({p, model.id, model.label, usage, model.accepts_image,
                         model.efforts, model.default_effort, std::move(workflow), {}});
        };
        if (p == ap::Path::ComfyUI) {
            for (const auto& w : e.workflows)
                if (w.approved && w.version) add(w.id);
        } else add({});
    }
    return result;
}

bool same_bounds(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool same_region(std::optional<Bounds> a, std::optional<Bounds> b) {
    return a.has_value() == b.has_value() && (!a || same_bounds(*a, *b));
}

bool contains(Bounds outer, Bounds inner) {
    return !inner.empty() && outer.left <= inner.left && outer.top <= inner.top &&
           outer.right >= inner.right && outer.bottom >= inner.bottom;
}

// Compare the actual parameters. A changed command cannot be acknowledged
// as a retry based on its ID, size, hash or rendered pixels alone.
bool same_batch(const LocalPlan& a, const LocalPlan& b) {
    if (!same_region(a.region, b.region)) return false;
    return std::ranges::equal(a.commands, b.commands, [](const auto& left, const auto& right) {
        return std::visit([&](const auto& l) {
            using T = std::decay_t<decltype(l)>;
            const auto* r = std::get_if<T>(&right);
            if (!r) return false;
            if constexpr (std::is_same_v<T, ink::Line>) {
                return l.tool == r->tool && l.radius == r->radius && l.spacing == r->spacing &&
                    std::ranges::equal(l.points, r->points, [](ink::Point x, ink::Point y) {
                        return x.x == y.x && x.y == y.y && x.pressure == y.pressure;
                    });
            } else if constexpr (std::is_same_v<T, ink::SelectLayer>) return l.slot == r->slot;
            else if constexpr (std::is_same_v<T, ink::Visibility>) return l.visible == r->visible;
            else if constexpr (std::is_same_v<T, ink::Opacity>) return l.value == r->value;
            else if constexpr (std::is_same_v<T, ink::Comment>) return l == *r;
            else return std::is_same_v<T, ink::NewLayer>;
        }, left);
    });
}

bool same_batch(const Overlay& a, const Overlay& b) {
    return same_region(a.region, b.region) && a.mask == b.mask &&
        std::ranges::equal(a.drawing.operations, b.drawing.operations, [](const Operation& x, const Operation& y) {
            return x.tool == y.tool && x.dab.x == y.dab.x && x.dab.y == y.dab.y &&
                   x.dab.radius == y.dab.radius && x.dab.alpha == y.dab.alpha;
        });
}

bool same_batch(const Patch& a, const Patch& b) {
    return same_bounds(a.region, b.region) && a.mask == b.mask &&
           a.raster.width == b.raster.width && a.raster.height == b.raster.height &&
           a.raster.pixels == b.raster.pixels;
}
} // namespace

std::span<const OperationInfo> operations() { return registry; }

const OperationInfo* find_operation(std::string_view name) {
    const auto it = std::ranges::find(registry, name, &OperationInfo::name);
    return it == registry.end() ? nullptr : &*it;
}

Problem problem(Error e) {
    const auto i = static_cast<std::size_t>(e);
    return i < problems.size() ? problems[i] : problems[static_cast<std::size_t>(Error::Invalid)];
}

// One serialized writer. Keeping the interpreter at a stable address matters:
// an in-progress Stroke refers to its proposal canvas.
struct Controller::Impl final : provider::Transport {
    struct Work {
        Id id{};
        std::uint64_t owner{};
        Client origin{};
        Target source{};
        ap::Mode mode{};
        Bounds region{};
        std::shared_ptr<const Confirmation> frozen;
        std::optional<Delivery> reply;
        std::unique_ptr<ink::Interpreter> interpreter;
        std::unique_ptr<edit::Document> candidate;
        edit::Review comparison{};
        std::uint64_t serial{};
        Adopt approval{};
        std::size_t changed{};
        bool ready{};
        [[nodiscard]] bool readable(const Permit& p) const {
            return owner == p.owner && (!p.region || region.empty() || contains(*p.region, region));
        }
        [[nodiscard]] std::span<const std::uint8_t> mask() const {
            if (!frozen) return {};
            return frozen->prompt->options.context.mask;
        }
    };
    struct Receipt {
        std::uint64_t sequence{};
        std::uint64_t owner{};
        Target target{};
        Id copy{};
        std::optional<Bounds> region;
        std::optional<Acknowledgement> acknowledgement;
        std::variant<std::monostate, StrokeBatch, LocalPlan, Send, Adopt, Overlay, Step, Patch> args;
        Bounds damage{};
        LayerId added{};
        std::size_t changed{};

        bool readable(const Permit& p) const {
            return owner == p.owner && (!p.region || (region && contains(*p.region, *region)));
        }
        bool matches(const Call& c) const {
            if (!acknowledgement || acknowledgement->operation != c.operation ||
                target != c.target || copy != c.copy || sequence != c.sequence) return false;
            return std::visit([&](const auto& arg) {
                using T = std::decay_t<decltype(arg)>;
                const auto* other = std::get_if<T>(&c.arguments);
                if constexpr (std::is_same_v<T, LocalPlan> || std::is_same_v<T, Overlay> ||
                              std::is_same_v<T, Patch>) return other && same_batch(*other, arg);
                else return !std::is_same_v<T, std::monostate> && other && *other == arg;
            }, args);
        }
    };

    std::unique_ptr<integration::Session> owned;
    integration::Session* live{};
    provider::Transport* transport{};
    std::unique_ptr<provider::Adapter> adapter;
    std::unique_ptr<ap::PromptEditor> editor = std::make_unique<ap::PromptEditor>();
    std::shared_ptr<const ap::Request> input;
    std::unique_ptr<Work> work;
    std::unique_ptr<edit::Document> published;
    Id copy_id{};
    std::uint64_t copy_owner{}, provider_owner{};
    Phase phase{};
    Receipt last;
    bool exchanging{};

    ~Impl() override { close(Phase::Cancelled); }
    [[nodiscard]] const core::Document& doc() const { return live->document(); }
    [[nodiscard]] Bounds paper() const { return {0, 0, doc().layers().width(), doc().layers().height()}; }
    [[nodiscard]] bool uncertain() const { return adapter && adapter->status().needs_reconciliation(); }
    [[nodiscard]] bool matches(provider::Key key) const {
        return !exchanging && work && work->frozen && work->frozen->provider.key == key;
    }
    void invalidate() {
        if (!work) return;
        work->approval = {};
        if (phase == Phase::Reviewed) phase = Phase::Received;
    }
    void close(Phase);
    provider::Failure submit(provider::Packet) override;
    bool cancel(provider::Key) override;

    [[nodiscard]] Status status(bool copy, const Permit&) const;
    [[nodiscard]] Error inspect(const Call&, const Permit&, Outcome&) const;
    [[nodiscard]] Error stroke(const StrokeBatch&, bool copy, const Permit&, Outcome&);
    [[nodiscard]] Error patch(const Patch&, Outcome&);
    [[nodiscard]] Error prepare(Client, const Instruction&, Outcome&);
    [[nodiscard]] Error send(const Permit&, const Send&, Outcome&);
    [[nodiscard]] Error direct(Client, const LocalPlan&);
    [[nodiscard]] Error overlay(Client, const Overlay&);
    [[nodiscard]] Error pause(bool);
    [[nodiscard]] Error advance(const Step&, bool);
    [[nodiscard]] Error stage(const Raster*);
    [[nodiscard]] Error compare(const Compare&, Outcome&);
    [[nodiscard]] Error accept(const Adopt&, Outcome&);
    [[nodiscard]] Error execute(Client, const Permit&, const Call&, Op, Outcome&);
    [[nodiscard]] Outcome run(Client, const Permit&, const Call&);
};

void Controller::Impl::close(Phase terminal) {
    if (!work) return;
    const auto id = work->id;
    if (work->frozen) {
        const auto pid = work->frozen->prompt->id;
        if (adapter->review()) (void)adapter->cancel(id);
        if (editor->cancel(pid) && !uncertain())
            (void)editor->report(pid, work->source, ap::Report::Stopped);
    }
    if (live->proposals().scope(id)) (void)live->cancel(id);
    work.reset();
    input.reset();
    phase = terminal;
}

namespace {
struct Exchange {
    bool& busy;
    explicit Exchange(bool& b) : busy(b) { busy = true; }
    ~Exchange() { busy = false; }
};

} // namespace

// PromptEditor attenuates alpha by mask coverage. Adapter only conceals
// zeroes. Cross-check the two independently prepared packets before allowing
// the approved (attenuated) bytes to leave this boundary.
provider::Failure Controller::Impl::submit(provider::Packet packet) {
    constexpr auto refused = provider::Failure::Rejected;
    if (!matches(packet.key) || !input || input->review != work->frozen->prompt ||
        packet.destination != input->review->destination || packet.json != work->frozen->provider.json ||
        packet.mask != input->review->options.context.mask ||
        !same_bounds(packet.region.value_or(Bounds{}), work->region)) return refused;
    if (input->planes.empty()) {
        if (!packet.alpha.empty()) return refused;
    } else {
        const auto& plane = input->planes.front();
        if (input->planes.size() != 1 || plane.layer != work->source.layer ||
            plane.alpha.size() != packet.alpha.size() ||
            (!packet.mask.empty() && packet.mask.size() != packet.alpha.size())) return refused;
        for (std::size_t i = 0; i < packet.alpha.size(); ++i) {
            const unsigned weight = packet.mask.empty() ? 255u : packet.mask[i];
            if ((packet.alpha[i] * weight + 127u) / 255u != plane.alpha[i]) return refused;
            packet.alpha[i] = plane.alpha[i];
        }
    }
    Exchange guard(exchanging);
    return transport->submit(std::move(packet));
}

bool Controller::Impl::cancel(provider::Key key) {
    if (!matches(key)) return false;
    Exchange guard(exchanging);
    return transport->cancel(key);
}

Controller::Controller() : impl_(std::make_unique<Impl>()) {}
Controller::Controller(integration::Session& s) : Controller() { impl_->live = &s; }
Controller::~Controller() = default;

const integration::Session* Controller::session() const { return impl_->live; }
const edit::Document* Controller::working_copy() const { return impl_->published.get(); }

std::unique_ptr<edit::Document> Controller::take_copy(Id id) {
    auto& h = *impl_;
    if (h.exchanging || !id || id != h.copy_id || h.doc().drawing()) return {};
    h.copy_id = 0;
    return std::move(h.published);
}

bool Controller::bind(provider::Endpoint endpoint, std::uint64_t revision, provider::Transport& t) {
    auto& h = *impl_;
    if (!h.live || h.work || h.exchanging || h.uncertain() ||
        revision <= h.editor->catalog().revision || endpoint.models.size() > 512 ||
        endpoint.workflows.size() > 512) return false;
    auto editor = std::make_unique<ap::PromptEditor>();
    if (!editor->set_catalog(offers(endpoint, revision))) return false;
    h.adapter = std::make_unique<provider::Adapter>(*h.live, std::move(endpoint), h);
    h.editor = std::move(editor);
    h.transport = &t;
    return true;
}

const ap::Catalog& Controller::catalog() const { return impl_->editor->catalog(); }
const provider::Endpoint* Controller::endpoint() const {
    return impl_->adapter ? &impl_->adapter->endpoint() : nullptr;
}

core::Result Controller::pen(InkEvent event, Brush brush) {
    auto& h = *impl_;
    if (!h.live || h.exchanging) return {Verdict::Invalid};
    if (event.event == Event::Begin) h.invalidate();
    return h.live->mapped_ink(event, brush);
}

std::optional<core::Result> Controller::pointer(input::PointerInput p) {
    auto& h = *impl_;
    if (!h.live || h.exchanging) return {};
    auto r = h.live->pointer(p);
    if (r && p.action == input::Action::Down) h.invalidate();
    return r;
}

std::optional<core::Result> Controller::capture_lost() {
    return impl_->live && !impl_->exchanging ? impl_->live->capture_lost() : std::nullopt;
}

Status Controller::Impl::status(bool copy, const Permit& p) const {
    Status s;
    if (!live) return s;
    s.target = copy ? published->target() : doc().target();
    if (copy_owner == p.owner) s.copy = copy_id;
    s.width = doc().layers().width();
    s.height = doc().layers().height();
    s.layers = copy ? published->layer_count() : doc().layers().layer_count() - 1;
    s.undo = copy ? published->undo_depth() : doc().undo_depth();
    s.redo = copy ? published->redo_depth() : doc().redo_depth();
    s.drawing = doc().drawing();
    s.last_sequence = last.sequence;
    if (work && !work->readable(p)) return s;
    s.phase = phase;
    if (adapter && provider_owner == p.owner && (!work || work->frozen || uncertain()))
        s.provider = adapter->status();
    if (work) {
        s.request = work->id;
        s.source = work->source;
        s.origin = work->origin;
        s.can_compare = work->ready && live->proposals().scope(work->id) && !s.drawing &&
                        doc().target() == work->source;
        s.percent = work->frozen ? s.provider.percent : work->ready ? 100 : 0;
        if (work->interpreter) s.completed_commands = work->interpreter->completed_commands();
    }
    return s;
}

Error Controller::Impl::inspect(const Call& c, const Permit& p, Outcome& out) const {
    if (last.readable(p)) out.acknowledgement = last.acknowledgement;
    if (c.copy) {
        for (std::size_t i = 0; i < published->layer_count(); ++i) {
            const auto item = published->layer_at(i);
            out.layers.push_back({item.info, item.locked});
        }
    } else {
        const auto& layers = doc().layers();
        for (std::size_t i = 1; i < layers.layer_count(); ++i) {
            const auto info = layers.layer_at(i);
            out.layers.push_back({info, doc().locked(info.id)});
        }
        if (p.propose && work && work->readable(p)) out.confirmation = work->frozen;
    }
    return Error::None;
}

namespace {
// Source over in straight RGBA. Keep the stroke's full 16-bit coverage
// until the final rounding. Erasure preserves the underlying straight RGB.
edit::Rgba8 paint(edit::Rgba8 base, InkColor color, bool eraser, std::uint16_t coverage) {
    if (!coverage) return base;
    const std::uint64_t old = base.a * (65535u - coverage);
    const std::uint64_t added = eraser ? 0u : coverage * 255u;
    const auto sum = old + added;
    base.a = static_cast<std::uint8_t>((sum + 32767u) / 65535u);
    if (eraser || !base.a) return base;
    const auto channel = [=](unsigned from, unsigned to) {
        return static_cast<std::uint8_t>((old * from + added * to + sum / 2) / sum);
    };
    return {channel(base.r,color.r), channel(base.g,color.g), channel(base.b,color.b), base.a};
}
} // namespace

// One bounded sequence is one contact, including pressure gaps. Validate
// the entire stroke with the same interpreter used for provider commands.
Error Controller::Impl::stroke(const StrokeBatch& batch, bool copy, const Permit& p, Outcome& out) {
    const int radius = batch.radius;
    if (batch.color && (!copy || batch.eraser)) return Error::Unsupported;
    if (batch.points.empty() || batch.points.size() > ink::Limits::points ||
        radius < 1 || radius > ink::Limits::radius) return Error::Invalid;
    ink::Line line{!copy && batch.eraser ? ink::Tool::Eraser : ink::Tool::Brush,
                   batch.radius, batch.spacing, {}};
    line.points.reserve(batch.points.size());
    const auto sheet = paper();
    Bounds bounds;
    for (auto pt : batch.points) {
        if (!inside(sheet, pt.x, pt.y)) return Error::Invalid;
        bounds.include({std::max(0,pt.x-radius), std::max(0,pt.y-radius),
                        std::min(sheet.right,pt.x+radius+1), std::min(sheet.bottom,pt.y+radius+1)});
        line.points.push_back({pt.x, pt.y, pt.pressure});
    }
    if (p.region && !contains(*p.region, bounds)) return Error::Denied;
    if (area(bounds) > max_area) return Error::Limit;
    // A copy can be revised even if the original layer has since been
    // locked. Use blank sparse paper for coverage, never the original pixels.
    std::optional<core::Document> blank;
    if (copy) {
        if (auto v = published->check(published->target()); v != Verdict::Ready) return translate(v);
        blank.emplace(p.document, sheet.right, sheet.bottom);
    }
    const auto& source = blank ? *blank : doc();
    ink::Interpreter validator;
    const auto verdict = validator.start(source, {1, source.target(), ink::Access::Draw, bounds},
                                         {1, source.target(), {std::move(line)}});
    if (verdict != Verdict::Ready) return translate(verdict);
    if (copy) {
        if (auto v = validator.advance(source,batch.points.size()); v != Verdict::Ready) return translate(v);
        const auto* view = validator.preview(source);
        if (!view) return Error::Invalid;
        const auto& coverage = view->layers().canvas(view->layers().selected_id());
        const auto color = batch.color.value_or(InkColor{});
        for (std::size_t i = 0; i < published->layer_count(); ++i) {
            const auto layer = published->layer_at(i);
            if (layer.info.id != published->target().layer) continue;
            Raster crop{bounds.right-bounds.left, bounds.bottom-bounds.top, {}};
            crop.pixels.reserve(area(bounds));
            for (int y = bounds.top; y < bounds.bottom; ++y)
                for (int x = bounds.left; x < bounds.right; ++x)
                    crop.pixels.push_back(paint(layer.image.pixels[index(sheet,x,y)], color,
                                                batch.eraser, coverage.alpha(x,y)));
            return patch({bounds, std::move(crop), {}}, out);
        }
        return Error::Invalid;
    }
    invalidate();
    constexpr std::uint32_t pointer_id = 1;
    const Brush brush{batch.radius, batch.spacing, batch.eraser};
    Event event = Event::Begin;
    for (auto pt : batch.points) {
        const Sample sample{pt.x, pt.y, static_cast<std::uint16_t>(pt.pressure), true};
        const auto r = live->mapped_ink({event, pointer_id, sample}, brush);
        out.damage.include(r.damage);
        if (r.verdict != Verdict::Ready) {
            if (event == Event::Move) (void)live->capture_lost();
            return r.history_limit_exceeded ? Error::Limit : translate(r.verdict);
        }
        event = Event::Move;
    }
    const auto end = live->mapped_ink({Event::End, pointer_id, {}}, brush);
    out.damage.include(end.damage);
    if (!end.committed) return end.history_limit_exceeded ? Error::Limit : Error::Invalid;
    return Error::None;
}

Error Controller::Impl::patch(const Patch& patch, Outcome& out) {
    const auto b = patch.region;
    if (!extent(b, paper().right, paper().bottom) || !geometry(patch.raster, b) ||
        area(b) > max_area || (!patch.mask.empty() && patch.mask.size() != area(b))) return Error::Invalid;
    edit::Selection selection{b, {}};
    if (!patch.mask.empty()) selection.mask = patch.mask;
    const auto source = published->target();
    auto request = published->prepare(source, selection);
    if (!request) return Error::Invalid;
    const auto id = request->id;
    const auto& image = patch.raster;
    try {
        const auto r = published->receive(id, source, {image.width, image.height, image.pixels});
        if (r == Verdict::Ready) {
            const auto view = published->compare(id);
            if (view && view->diff.changed) {
                const auto result = published->accept(view->review);
                if (result.committed) {
                    out.changed = view->diff.changed;
                    for (std::size_t i = 1; i < published->layer_count(); ++i)
                        if (published->layer_at(i-1).info.id == source.layer)
                            out.added = published->layer_at(i).info.id;
                } else (void)published->cancel(id);
                return translate(result, out);
            }
        }
        (void)published->cancel(id);
        return r == Verdict::Ready ? Error::NoChange : translate(r);
    } catch (...) {
        (void)published->cancel(id);
        throw;
    }
}

namespace {
Error provider_error(provider::Error e, Outcome& out) {
    out.provider_error = e;
    switch (e) {
    case provider::Error::None: return Error::None;
    case provider::Error::Busy: return Error::Busy;
    case provider::Error::Stale: return Error::Stale;
    case provider::Error::Consent: return Error::Denied;
    case provider::Error::NeedsReconciliation: return Error::Uncertain;
    default: return Error::Provider;
    }
}

// Bound even a deferred reply before taking ownership. Tool permissions,
// geometry and per-point costs are enforced by Interpreter before execution.
bool bounded(const std::vector<ink::Command>& commands) {
    if (commands.empty() || commands.size() > ink::Limits::commands) return false;
    std::size_t points = ink::Limits::points, bytes = ink::Limits::text_bytes;
    for (const auto& command : commands) {
        if (const auto* line = std::get_if<ink::Line>(&command)) {
            if (line->points.size() > points) return false;
            points -= line->points.size();
        } else if (const auto* note = std::get_if<ink::Comment>(&command)) {
            if (note->text.size() > bytes || !text(note->text, ink::Limits::comment_bytes)) return false;
            bytes -= note->text.size();
        }
    }
    return true;
}

Error compile_overlay(integration::Edit& edit, const Drawing& plan, Mode mode, Bounds region,
                      std::span<const std::uint8_t> mask, const LayerModel& layers) {
    Draft scope;
    scope.mode = mode;
    scope.region = region;
    if (!mask.empty()) {
        if (mask.size() != area(region)) return Error::Invalid;
        scope.mask.reserve(mask.size());
        for (auto value : mask) {
            if (value != 0 && value != 255) return Error::Unsupported;
            scope.mask.push_back(value ? 1 : 0);
        }
    }
    return drawing_edit(plan, scope, layers, edit) ? Error::None : Error::Invalid;
}
} // namespace

Error Controller::Impl::prepare(Client client, const Instruction& d, Outcome& out) {
    if (uncertain()) return Error::Uncertain;
    if (!adapter || !d.context.references.empty() ||
        (d.mode == ap::Mode::Generate && d.context.scope != ap::Scope::TextOnly) ||
        (d.mode != ap::Mode::PartialEdit && d.context.scope == ap::Scope::Mask))
        return Error::Unsupported;
    if (d.context.mask.size() > max_area || d.settings.size() > 1024 ||
        d.model.size() > 128 || d.effort.size() > 128 || d.workflow.size() > 128)
        return Error::Limit;
    for (const auto& [port, value] : d.settings) {
        const auto* string = std::get_if<std::string>(&value);
        if (port.name.size() > 128 || (string && string->size() > 128)) return Error::Limit;
    }
    if (!editor->set_text(d.text) ||
        !editor->configure({doc().target(), d.mode, d.path, d.model, d.effort, d.workflow, d.context}))
        return Error::Invalid;
    const auto pid = editor->prepare(doc());
    if (!pid) return Error::Invalid;
    const auto prompt = editor->review();
    const auto& o = prompt->options;
    const auto& context = o.context;
    provider::Draft draft{route(o.path), purpose(o.mode), o.target, prompt->text, o.model,
                          o.effort, o.workflow, d.settings, {}, context.mask};
    if (context.scope != ap::Scope::TextOnly) draft.region = context.region;
    // The host can present one image. Report that limit consistently even
    // when the adapter itself rejects multi-image drafts before review.
    if (draft.provider == provider::Provider::GPTImage) {
        for (const auto& model : adapter->endpoint().models) {
            if (model.provider != draft.provider || model.id != draft.model) continue;
            for (const auto& param : model.parameters) {
                if (param.name != "n") continue;
                const auto it = draft.settings.find({0, "n"});
                const auto& count = it == draft.settings.end() ? param.initial : it->second;
                const auto* u = std::get_if<std::uint64_t>(&count);
                const auto* i = std::get_if<std::int64_t>(&count);
                if ((u && *u > 1) || (i && *i > 1)) {
                    (void)editor->cancel(pid);
                    return Error::Unsupported;
                }
            }
        }
    }
    if (const auto e = adapter->prepare(std::move(draft)); e != provider::Error::None) {
        out.problem_node = adapter->problem_node();
        (void)editor->cancel(pid);
        return provider_error(e, out);
    }
    const auto& r = *adapter->review();
    // This boundary can reconcile exactly one returned plane. Check the
    // resolved value (including model defaults), not just caller overrides.
    if (r.key.provider == provider::Provider::GPTImage) {
        const auto it = std::ranges::find_if(r.request.settings, [](const auto& entry) {
            return entry.first.node == 0 && entry.first.name == "n";
        });
        if (it != r.request.settings.end()) {
            const auto* count = std::get_if<std::uint64_t>(&it->second);
            const auto* signed_count = std::get_if<std::int64_t>(&it->second);
            if ((!count || *count != 1) && (!signed_count || *signed_count != 1)) {
                (void)adapter->cancel(r.key.id);
                (void)editor->cancel(pid);
                return Error::Unsupported;
            }
        }
    }
    try {
        auto next = std::make_unique<Work>();
        next->id = r.key.id;
        next->origin = client;
        next->source = o.target;
        next->mode = o.mode;
        next->region = r.request.region.value_or(Bounds{});
        next->frozen = std::make_shared<const Confirmation>(Confirmation{prompt, r});
        out.confirmation = next->frozen;
        work = std::move(next);
        phase = Phase::Prepared;
        return Error::None;
    } catch (...) {
        (void)adapter->cancel(r.key.id);
        (void)editor->cancel(pid);
        throw;
    }
}

Error Controller::Impl::send(const Permit& p, const Send& s, Outcome& out) {
    if (!work || !work->frozen || s.request != work->id) return Error::WrongJob;
    if (phase != Phase::Prepared) return Error::WrongPhase;
    const auto& review = *work->frozen;
    const auto& prompt = *review.prompt;
    const bool generation = review.provider.key.output == provider::Output::Image;
    const bool quota = prompt.usage == ap::Usage::Quota;
    if (s.catalog_revision != prompt.catalog_revision) return Error::Stale;
    if (p.send != review.provider.key || p.destination != prompt.destination ||
        !s.send || s.usage != prompt.usage || s.generate != generation || s.quota != quota ||
        (generation && !p.generate) || (quota && !p.quota)) return Error::Denied;
    if (auto v = live->status(); v != Verdict::Ready) return translate(v);
    try {
        if (!editor->approve(prompt.id, {s.send, s.usage})) return Error::Denied;
        input = editor->dispatch(prompt.id, doc());
        if (!input) {
            close(Phase::Failed);
            return Error::Stale;
        }
        const auto e = adapter->dispatch(s.request, {s.send, s.generate, s.quota});
        input.reset();
        if (e != provider::Error::None) {
            const auto error = provider_error(e, out);
            close(Phase::Failed);
            return uncertain() ? Error::Uncertain : error;
        }
        phase = Phase::Running;
        return Error::None;
    } catch (...) {
        close(Phase::Failed);
        throw;
    }
}

bool Controller::progress(provider::Key key, int value, provider::NodeId node) {
    auto& h = *impl_;
    if (!h.matches(key) || h.phase != Phase::Running || value <= h.adapter->status().percent ||
        !h.adapter->progress(key, value, node)) return false;
    return h.editor->progress(h.work->frozen->prompt->id, value);
}

bool Controller::receive(provider::Key key, Delivery&& reply) {
    auto& h = *impl_;
    if (!h.matches(key) || h.phase != Phase::Running || key.target != h.doc().target()) return false;
    auto& work = *h.work;
    if (const auto* answer = std::get_if<integration::Advice>(&reply)) {
        if (key.output != provider::Output::Text || !text(answer->text, 4096, true)) return false;
    } else if (const auto* plan = std::get_if<ink::Program>(&reply)) {
        if ((key.output != provider::Output::Tools && key.output != provider::Output::Annotations) ||
            plan->request != key.id || plan->target != key.target || !bounded(plan->commands)) return false;
    } else if (const auto* dabs = std::get_if<Drawing>(&reply)) {
        if (key.output != provider::Output::Tools || work.mode == ap::Mode::FullRedraw ||
            dabs->operations.empty() || dabs->operations.size() > max_dabs + 1) return false;
    } else if (const auto* raster = std::get_if<Raster>(&reply)) {
        if (key.output != provider::Output::Image || !geometry(*raster, work.region)) return false;
    } else return false;

    // A pen may own the document. Only move the bounded envelope here.
    // No rasterization, document copy, selection or history change on arrival.
    if (!h.adapter->finish(key, provider::Failure::None)) return false;
    (void)h.editor->report(work.frozen->prompt->id, key.target, ap::Report::Completed);
    static_assert(std::is_nothrow_move_constructible_v<Delivery>);
    work.reply.emplace(std::move(reply));
    h.phase = Phase::Received;
    return true;
}

bool Controller::fail(provider::Key key, provider::Failure failure) {
    auto& h = *impl_;
    if (!h.matches(key) || (h.phase != Phase::Running && h.phase != Phase::Paused) ||
        (failure != provider::Failure::Offline && failure != provider::Failure::Rejected &&
         failure != provider::Failure::Resource && failure != provider::Failure::Unknown) ||
        !h.adapter->finish(key, failure)) return false;
    (void)h.editor->report(h.work->frozen->prompt->id, key.target, ap::Report::Failed);
    h.close(Phase::Failed);
    return true;
}

bool Controller::reconcile(provider::Key key, provider::Receipt receipt) {
    auto& h = *impl_;
    if (h.exchanging || !h.adapter || !h.adapter->reconcile(key, receipt)) return false;
    if (h.editor->phase() == ap::Phase::Cancelling)
        (void)h.editor->report(h.editor->review()->id, key.target, ap::Report::Stopped);
    return true;
}

Error Controller::Impl::direct(Client client, const LocalPlan& plan) {
    const auto region = plan.region.value_or(paper());
    if (!extent(region, paper().right, paper().bottom) ||
        area(region) > max_area) return Error::Invalid;
    auto next = std::make_unique<Work>();
    next->origin = client;
    next->source = doc().target();
    next->mode = ap::Mode::Collaborate;
    next->region = region;
    next->interpreter = std::make_unique<ink::Interpreter>();
    // Reserve only a session identity. This path never dispatches a packet.
    const auto id = live->prepare({next->source, integration::Kind::Edit, "local", "ink", region});
    if (!id) return Error::Busy;
    try {
        const auto r = next->interpreter->start(doc(), {id, next->source, ink::Access::Draw, region},
                                                {id, next->source, plan.commands});
        if (r != Verdict::Ready) {
            (void)live->cancel(id);
            return translate(r);
        }
    } catch (...) {
        (void)live->cancel(id);
        throw;
    }
    next->id = id;
    work = std::move(next);
    phase = Phase::Received;
    return Error::None;
}

Error Controller::Impl::overlay(Client client, const Overlay& plan) {
    const auto region = plan.region.value_or(paper());
    if (!extent(region, paper().right, paper().bottom)) return Error::Invalid;
    if (area(region) > max_area) return Error::Limit;
    integration::Edit edits;
    if (auto e = compile_overlay(edits, plan.drawing, Mode::Collaborate, region, plan.mask,
                                 doc().layers()); e != Error::None) return e;
    auto next = std::make_unique<Work>();
    next->origin = client;
    next->source = doc().target();
    next->mode = ap::Mode::Collaborate;
    next->region = region;
    const auto id = live->prepare({next->source, integration::Kind::Edit, "local", "overlay", region});
    if (!id) return Error::Busy;
    try {
        // S3 requires its own local Pending transition. The detached input
        // is destroyed here. No Adapter or Transport is consulted.
        if (!live->dispatch(id, integration::Consent::Granted) ||
            !live->receive(id, next->source, std::move(edits))) {
            (void)live->cancel(id);
            return Error::Invalid;
        }
    } catch (...) {
        (void)live->cancel(id);
        throw;
    }
    next->id = id;
    next->ready = true;
    work = std::move(next);
    phase = Phase::Received;
    return Error::None;
}

Error Controller::Impl::pause(bool stop) {
    if (work->ready || work->mode != ap::Mode::Collaborate ||
        (stop ? phase != Phase::Running && phase != Phase::Received : phase != Phase::Paused))
        return Error::WrongPhase;
    if (work->interpreter) {
        auto& engine = *work->interpreter;
        if (stop ? !engine.pause() : engine.resume(doc()) != Verdict::Ready)
            return Error::WrongPhase;
    } else if (!work->reply) {
        const auto pid = work->frozen->prompt->id;
        if (stop ? !editor->pause(pid) : !editor->resume(pid)) return Error::WrongPhase;
    }
    phase = stop ? Phase::Paused : (work->interpreter || work->reply) ? Phase::Received : Phase::Running;
    return Error::None;
}

namespace {
bool drawn_extent(const ink::Program& plan, ink::Tool tool) {
    for (const auto& op : plan.commands) {
        const auto* line = std::get_if<ink::Line>(&op);
        if (!line || line->tool != tool) continue;
        std::optional<ink::Point> start;
        for (const auto& p : line->points) {
            if (!p.pressure) {
                start.reset();
                continue;
            }
            if (start && (start->x != p.x || start->y != p.y)) return true;
            start = p;
        }
    }
    return false;
}

// The original selected layer in this revision is black with varying
// coverage. Preserve straight alpha in the copy, including semi-transparent
// red over ink. A full redraw starts on transparent paper.
edit::Rgba8 composite(edit::Rgba8 base, unsigned ink_alpha, unsigned red) {
    const auto over = [](unsigned top, unsigned bottom) {
        return top + (bottom * (65535u - top) + 32767u) / 65535u;
    };
    const auto alpha = over(red, over(ink_alpha, base.a * 257u));
    if (!alpha) return {};
    return {static_cast<std::uint8_t>((255u * red + alpha / 2) / alpha), 0, 0,
            static_cast<std::uint8_t>((alpha + 128u) / 257u)};
}

bool only_adds_one_pixel(const edit::Comparison& view) {
    unsigned additions = 0;
    for (std::size_t i = 0; i < view.difference.size(); ++i) {
        if (!view.difference[i]) continue;
        if (view.original.pixels[i].a) return false;
        if (view.proposed.pixels[i].a && ++additions > 1) return false;
    }
    return true;
}
} // namespace

Error Controller::Impl::stage(const Raster* raster) {
    const auto region = work->region;
    const bool redraw = work->mode == ap::Mode::FullRedraw;
    const auto* preview = work->interpreter ? work->interpreter->preview(doc()) : nullptr;
    if (!raster && !preview) return Error::Invalid;
    if (preview) {
        const auto& recording = *work->interpreter->recording();
        if (work->mode == ap::Mode::Redline &&
            (preview->comments().empty() || !drawn_extent(recording, ink::Tool::Red))) return Error::Invalid;
        if (redraw && !drawn_extent(recording, ink::Tool::Brush)) return Error::Invalid;
    }

    // The accepted working copy must survive subsequent edits and destruction
    // of the manuscript. Keep no borrowed source pointer in that document.
    auto candidate = [&] {
        edit::Document snapshot(doc(), work->source);
        const auto selected = snapshot.layer_at(0);
        return std::make_unique<edit::Document>(work->source, std::span{&selected, 1});
    }();
    edit::Selection selection{region, {}};
    if (!work->mask().empty()) selection.mask = work->mask();
    auto request = candidate->prepare(work->source, selection);
    if (!request) return Error::Limit;

    const auto width = region.right - region.left, height = region.bottom - region.top;
    if (preview) {
        // Reuse the crop. Document::receive applies partial coverage once.
        for (int y = region.top; y < region.bottom; ++y) {
            for (int x = region.left; x < region.right; ++x) {
                auto& pixel = request->pixels[index(region, x, y)];
                const auto black = 65535u - preview->layers().sample_gray(x, y);
                pixel = composite(redraw ? edit::Rgba8{} : pixel, black, preview->corrections().alpha(x, y));
            }
        }
    }
    const auto& pixels = raster ? raster->pixels : request->pixels;
    const auto id = request->id;
    if (const auto verdict = candidate->receive(id, work->source, {width, height, pixels});
        verdict != Verdict::Ready) return translate(verdict);
    const auto view = candidate->compare(id);
    if (!view) return Error::Invalid;
    if (!view->diff.changed) return Error::NoChange;
    if (redraw && only_adds_one_pixel(*view)) return Error::Invalid;
    work->candidate = std::move(candidate);
    work->comparison = view->review; // internal check only, no public approval
    return Error::None;
}

Error Controller::Impl::advance(const Step& step, bool replay) {
    if (!step.steps || step.steps > max_steps) return Error::Invalid;
    if (phase == Phase::Paused) return Error::Busy;
    if (replay ? !work->ready || !work->interpreter
               : phase != Phase::Received || work->ready) return Error::WrongPhase;
    if (auto v = live->status(); v != Verdict::Ready) return translate(v);
    if (replay) {
        invalidate();
        work->ready = false;
        work->candidate.reset();
    }
    auto fail_work = [&](Error e) {
        close(Phase::Failed);
        return e;
    };
    try {
        if (work->reply) {
            auto& reply = *work->reply;
            if (const auto* program = std::get_if<ink::Program>(&reply)) {
                auto engine = std::make_unique<ink::Interpreter>();
                const auto access = work->mode == ap::Mode::Redline ? ink::Access::Correct : ink::Access::Draw;
                const auto v = engine->start(doc(), {work->id, work->source, access, work->region}, *program);
                if (v != Verdict::Ready) return fail_work(translate(v));
                work->interpreter = std::move(engine);
                work->reply.reset();
            } else if (const auto* answer = std::get_if<integration::Advice>(&reply)) {
                auto notice = *answer;
                for (char& c : notice.text)
                    if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                if (!live->receive(work->id, work->source, std::move(notice))) return fail_work(Error::Invalid);
            } else if (const auto* drawing = std::get_if<Drawing>(&reply)) {
                integration::Edit edit;
                const auto mode = work->mode == ap::Mode::Collaborate ? Mode::Collaborate : Mode::Partial;
                const auto e = compile_overlay(edit, *drawing, mode, work->region, work->mask(), doc().layers());
                if (e != Error::None) return fail_work(e);
                if (!live->receive(work->id, work->source, std::move(edit))) return fail_work(Error::Invalid);
            } else {
                if (auto e = stage(&std::get<Raster>(reply)); e != Error::None) return fail_work(e);
                work->reply.reset();
            }
        }
        if (work->interpreter) {
            auto& engine = *work->interpreter;
            const auto v = replay ? engine.replay(doc(), step.steps) : engine.advance(doc(), step.steps);
            if (v != Verdict::Ready) return fail_work(translate(v));
            if (engine.phase() != ink::Phase::Complete) return Error::None;
            if (auto e = stage(nullptr); e != Error::None) return fail_work(e);
        }
        work->ready = true;
        return Error::None;
    } catch (...) {
        close(Phase::Failed);
        throw;
    }
}

Error Controller::Impl::compare(const Compare& c, Outcome& out) {
    if (!work->ready || (phase != Phase::Received && phase != Phase::Reviewed)) return Error::WrongPhase;
    invalidate();
    if (c.stride < 1 || c.stride > 32768 ||
        (c.view != View::Original && c.view != View::Proposal && c.view != View::Difference))
        return Error::Invalid;
    if (auto v = live->status(); v != Verdict::Ready) return translate(v);
    const auto id = work->id;
    const auto region = work->region;
    Surface destination{};
    if (work->mode == ap::Mode::Consult) {
        if (c.view != View::Proposal || c.stride != 1 || !live->preview(id)) return Error::Invalid;
        out.answer = std::get<integration::Advice>(*work->reply).text;
    } else if (work->candidate) {
        const auto view = work->candidate->compare(work->comparison.id);
        if (!view) return Error::Invalid;
        if (work->interpreter && c.comments) {
            const auto notes = work->interpreter->preview(doc())->comments();
            out.comments.assign(notes.begin(), notes.end());
        }
        out.damage = view->diff.bounds;
        out.changed = view->diff.changed;
        const auto full = paper();
        const auto e = sample_view(out, region, c.stride, [&](int x, int y) {
            const auto i = index(full, x, y);
            const Pixel before = expand(view->original.pixels[i]), after = expand(view->proposed.pixels[i]);
            return c.view == View::Original ? before : c.view == View::Proposal ? after : difference(before, after);
        });
        if (e != Error::None) return e;
        work->comparison = view->review;
        destination = Surface::WorkingCopy;
    } else {
        if (!live->preview(id)) return Error::Invalid;
        const auto& layers = doc().layers();
        // Use S3's rendered preview, which references the exact proposal
        // accepted by the document. Keep the original selection and layer IDs.
        Review render;
        render.region = region;
        render.pixels.resize(area(region));
        overlay_view(render, View::Proposal, *live, {id, work->source, work->origin, Mode::Partial, Method::Codex});
        for (int y = region.top; y < region.bottom; ++y)
            for (int x = region.left; x < region.right; ++x)
                if (render.pixels[index(region, x, y)] != manuscript(layers, x, y)) {
                    ++out.changed;
                    out.damage.include({x, y, x + 1, y + 1});
                }
        const auto e = sample_view(out, region, c.stride, [&](int x, int y) {
            const auto before = manuscript(layers, x, y), after = render.pixels[index(region, x, y)];
            return c.view == View::Original ? before : c.view == View::Proposal ? after : difference(before, after);
        });
        if (e != Error::None) return e;
        destination = Surface::Manuscript;
    }
    if (destination != Surface::None && c.view == View::Proposal && c.stride == 1) {
        if (work->serial == std::numeric_limits<std::uint64_t>::max()) return Error::Limit;
        out.approval = work->approval = {id, ++work->serial, destination};
        work->changed = out.changed;
    }
    phase = Phase::Reviewed;
    return Error::None;
}

Error Controller::Impl::accept(const Adopt& approval, Outcome& out) {
    if (phase != Phase::Reviewed || !approval.review || approval != work->approval)
        return Error::WrongPhase;
    if (auto v = live->status(); v != Verdict::Ready) return translate(v);
    core::Result result{Verdict::Invalid};
    if (approval.destination == Surface::WorkingCopy && work->candidate) {
        if (published) return Error::Busy;
        result = work->candidate->accept(work->comparison);
        if (result.committed) {
            published = std::move(work->candidate);
            copy_id = work->id;
            copy_owner = work->owner;
            out.added = published->layer_at(1).info.id;
        }
    } else if (approval.destination == Surface::Manuscript && !work->candidate) {
        result = live->accept(work->id);
        if (result.committed) out.added = doc().layers().layer_at(doc().layers().layer_count() - 1).id;
    }
    if (result.committed) {
        out.changed = work->changed;
        close(Phase::Applied);
    } else invalidate();
    return translate(result, out);
}

namespace {
bool authorized(const Permit& p, Right r) {
    if (!p.read) return false;
    switch (r) {
    case Right::Read: return true;
    case Right::Edit: return p.edit;
    case Right::Propose: return p.propose;
    case Right::Send: return p.send.id && !p.destination.empty();
    case Right::Adopt: return p.adopt;
    }
    return false;
}

bool supports_copy(Op op) {
    return op == Op::Inspect || op == Op::Preview || op == Op::Select || op == Op::Stroke ||
           op == Op::Undo || op == Op::Redo || op == Op::Patch || op == Op::Lock;
}

// A region grant never silently crops an operation. Job controls use the
// frozen region, even when the request has gone stale and is being dismissed.
bool within_grant(Op op, const Arguments& args, Bounds allowed, Bounds paper) {
    if (!contains(paper, allowed)) return false;
    switch (op) {
    case Op::New: case Op::NewLayer: case Op::Select: case Op::Lock:
    case Op::Visible: case Op::Opacity: case Op::Undo: case Op::Redo:
        return false;
    case Op::Preview: return contains(allowed, std::get<Thumbnail>(args).region.value_or(paper));
    case Op::Direct: return contains(allowed, std::get<LocalPlan>(args).region.value_or(paper));
    case Op::Overlay: return contains(allowed, std::get<Overlay>(args).region.value_or(paper));
    case Op::Patch: return contains(allowed, std::get<Patch>(args).region);
    case Op::Prepare: {
        const auto& d = std::get<Instruction>(args);
        const auto& context = d.context;
        if (d.mode == ap::Mode::Consult && context.scope == ap::Scope::TextOnly) return true;
        return contains(allowed, context.scope == ap::Scope::Rectangle || context.scope == ap::Scope::Mask
                                   ? context.region : paper);
    }
    case Op::Stroke: // exact footprint checked during preflight
    case Op::Inspect: case Op::Catalog: case Op::Send: case Op::Advance: case Op::Replay:
    case Op::Pause: case Op::Resume: case Op::Compare: case Op::Hide: case Op::Accept:
    case Op::Reject: case Op::Cancel: return true;
    }
    return false;
}

Id job_id(const Arguments& args) {
    return std::visit([](const auto& a) -> Id {
        if constexpr (requires { a.request; }) return a.request;
        return 0;
    }, args);
}
} // namespace

Error Controller::Impl::execute(Client client, const Permit& p, const Call& c, Op op, Outcome& out) {
    const auto& args = c.arguments;
    switch (op) {
    case Op::New: {
        if (live) return Error::Busy;
        const auto dim = std::get<Paper>(args);
        if (c.target.layer || c.target.revision || dim.width < 1 || dim.height < 1 ||
            dim.width > 32768 || dim.height > 32768) return Error::Invalid;
        const auto n = area({0, 0, dim.width, dim.height});
        if (n > max_document) return Error::Limit;
        if (n > p.max_pixels) return Error::Denied;
        owned = std::make_unique<integration::Session>(c.target.document, dim.width, dim.height);
        live = owned.get();
        return Error::None;
    }
    case Op::Inspect: return inspect(c, p, out);
    case Op::Catalog:
        out.offers = editor->catalog();
        if (adapter) out.endpoint = adapter->endpoint();
        return Error::None;
    case Op::Preview: {
        const auto& request = std::get<Thumbnail>(args);
        const auto region = request.region.value_or(paper());
        if (!contains(paper(), region)) return Error::Invalid;
        if (!c.copy) return sample_view(out, region, request.stride, [&](int x, int y) {
            return manuscript(doc().layers(), x, y);
        });
        for (std::size_t i = 0; i < published->layer_count(); ++i) {
            const auto l = published->layer_at(i);
            if (l.info.id == c.target.layer)
                return sample_view(out, region, request.stride, [&](int x, int y) {
                    return expand(l.image.pixels[index(paper(), x, y)]);
                });
        }
        return Error::Invalid;
    }
    case Op::NewLayer: {
        const auto v = live->create_layer(c.target);
        if (v == Verdict::Ready) out.added = doc().target().layer;
        return translate(v);
    }
    case Op::Select: {
        const auto layer = std::get<LayerChoice>(args).layer;
        return translate(c.copy ? published->select_layer(c.target, layer) : live->select_layer(c.target, layer));
    }
    case Op::Lock: {
        const bool lock = std::get<LayerFlag>(args).value;
        return translate(c.copy ? published->set_locked(c.target, lock) : live->set_locked(c.target, lock));
    }
    case Op::Visible:
    case Op::Opacity: {
        const auto v = op == Op::Visible ? live->set_visible(c.target, std::get<LayerFlag>(args).value)
                                         : live->set_opacity(c.target, std::get<LayerOpacity>(args).value);
        if (v == Verdict::Ready && doc().target() != c.target) out.damage = paper();
        return translate(v);
    }
    case Op::Stroke: return stroke(std::get<StrokeBatch>(args), c.copy != 0, p, out);
    case Op::Undo: return translate(c.copy ? published->undo(c.target) : live->undo(), out);
    case Op::Redo: return translate(c.copy ? published->redo(c.target) : live->redo(), out);
    case Op::Patch: return patch(std::get<Patch>(args), out);
    case Op::Prepare: return prepare(client, std::get<Instruction>(args), out);
    case Op::Send: return send(p, std::get<Send>(args), out);
    case Op::Direct: return direct(client, std::get<LocalPlan>(args));
    case Op::Overlay: return overlay(client, std::get<Overlay>(args));
    case Op::Advance:
    case Op::Replay: return advance(std::get<Step>(args), op == Op::Replay);
    case Op::Pause:
    case Op::Resume: return pause(op == Op::Pause);
    case Op::Compare: return compare(std::get<Compare>(args), out);
    case Op::Hide:
        if (phase != Phase::Reviewed) return Error::WrongPhase;
        invalidate();
        return Error::None;
    case Op::Accept: return accept(std::get<Adopt>(args), out);
    case Op::Reject:
        if (phase != Phase::Received && phase != Phase::Reviewed) return Error::WrongPhase;
        close(Phase::Rejected);
        return Error::None;
    case Op::Cancel:
        close(Phase::Cancelled);
        return Error::None;
    }
    return Error::Unsupported;
}

Outcome Controller::Impl::run(Client client, const Permit& p, const Call& c) {
    Outcome out;
    const auto* found = find_operation(c.operation);
    const auto dispatch = [&]() -> Error {
        if (exchanging) return Error::Busy;
        if (!found) return Error::UnknownOperation;
        const auto op = found->id;
        if (!authorized(p, found->right) || (!p.operation.empty() && p.operation != found->name) ||
            !c.target.document || p.document != c.target.document ||
            (live && (p.document != doc().target().document || area(paper()) > p.max_pixels)))
            return Error::Denied;
        if (c.version != found->version) return Error::Unsupported;
        if (c.arguments.index() != found->argument_index) return Error::Invalid;
        if (!live && op != Op::New) return Error::WrongPhase;
        if (p.region && (!live || !within_grant(op, c.arguments, *p.region, paper()))) return Error::Denied;
        if ((c.copy && !supports_copy(op)) || (!c.copy && op == Op::Patch)) return Error::Unsupported;
        if (c.copy && copy_owner != p.owner) return Error::Denied;
        if (c.copy && c.copy != copy_id) return Error::Stale;
        if (op == Op::Send && (!adapter || p.send != adapter->status().key ||
            p.destination != adapter->endpoint().destination || p.send.target != c.target ||
            (std::get<Send>(c.arguments).quota && !p.quota) ||
            (std::get<Send>(c.arguments).generate && !p.generate)))
            return Error::Denied;
        if (op == Op::Send && uncertain()) return Error::Uncertain;

        // A shared sequence never wraps. Only the most recent exact batch,
        // step, submission or adoption can be acknowledged a second time.
        if (found->sequenced != (c.sequence != 0)) return Error::Sequence;
        if (c.sequence && c.sequence <= last.sequence) {
            if (!last.readable(p)) return Error::Denied;
            if (!last.matches(c)) return Error::Sequence;
            out.replayed = true;
            out.acknowledgement = last.acknowledgement;
            out.damage = last.damage;
            out.added = last.added;
            out.changed = last.changed;
            return Error::None;
        }

        const bool dismiss = op == Op::Cancel || op == Op::Reject || op == Op::Hide;
        if (work && job_id(c.arguments) && !work->readable(p)) return Error::Denied;
        if (live && op != Op::Inspect && op != Op::Catalog && op != Op::New) {
            if (dismiss) {
                if (!work || c.target != work->source) return Error::WrongJob;
            } else {
                const Target current = c.copy ? published->target() : doc().target();
                const auto status = check_proposal(current, c.target, doc().drawing());
                if (status != Verdict::Ready) {
                    if (doc().drawing()) invalidate();
                    return translate(status);
                }
            }
        }
        if (std::holds_alternative<Job>(c.arguments) || std::holds_alternative<Step>(c.arguments) ||
            std::holds_alternative<Adopt>(c.arguments) || std::holds_alternative<Compare>(c.arguments) ||
            std::holds_alternative<Send>(c.arguments)) {
            if (!work || work->id != job_id(c.arguments) ||
                (!dismiss && !live->proposals().scope(work->id)))
                return Error::WrongJob;
            if (c.target != work->source) return Error::Stale;
        }

        const bool creates_job = op == Op::Prepare || op == Op::Direct || op == Op::Overlay;
        if (creates_job && work) {
            // Retire only this owner's identity after native cancellation.
            // Pure queries never send cancellation messages.
            if (!work->readable(p) || live->proposals().scope(work->id)) return Error::Busy;
            close(Phase::Cancelled);
        }
        Receipt receipt;
        receipt.sequence = c.sequence;
        receipt.target = c.target;
        receipt.copy = c.copy;
        receipt.owner = p.owner;
        receipt.region = p.region;
        if (op == Op::Stroke) {
            const auto& batch = std::get<StrokeBatch>(c.arguments);
            if (batch.points.size() > ink::Limits::points) return Error::Limit;
            receipt.args = batch; // reserve the acknowledgement before the edit
        } else if (op == Op::Direct) {
            const auto& batch = std::get<LocalPlan>(c.arguments);
            if (!bounded(batch.commands)) return Error::Invalid;
            receipt.args = batch;
        } else if (op == Op::Overlay) {
            const auto& batch = std::get<Overlay>(c.arguments);
            if (batch.drawing.operations.size() > max_dabs + 1 || batch.mask.size() > max_area)
                return Error::Limit;
            receipt.args = batch;
        } else if (op == Op::Patch) {
            const auto& batch = std::get<Patch>(c.arguments);
            if (batch.raster.pixels.size() > max_area || batch.mask.size() > max_area) return Error::Limit;
            receipt.args = batch;
        } else if (op == Op::Advance || op == Op::Replay) receipt.args = std::get<Step>(c.arguments);
        else if (op == Op::Send) receipt.args = std::get<Send>(c.arguments);
        else if (op == Op::Accept) receipt.args = std::get<Adopt>(c.arguments);

        if (op == Op::Overlay || op == Op::Direct) {
            if (const auto v = doc().check(c.target); v != Verdict::Ready) return translate(v);
        }
        const auto e = execute(client, p, c, op, out);
        if (out.provider_error == provider::Error::Transport) {
            // The transport may have accepted the job before failing. Burn
            // its sequence without recording a successful acknowledgement.
            last = {};
            last.sequence = c.sequence;
            last.owner = p.owner;
        } else if (e == Error::None && c.sequence) {
            if (creates_job) work->owner = p.owner;
            if (op == Op::Prepare) provider_owner = p.owner;
            const bool copied = c.copy || (op == Op::Accept &&
                std::get<Adopt>(c.arguments).destination == Surface::WorkingCopy);
            const auto after = status(copied, p);
            const auto request = creates_job ? after.request : job_id(c.arguments);
            out.acknowledgement = Acknowledgement{c.sequence, found->name, after.target,
                copied ? copy_id : 0, request, after.undo, after.redo, after.phase};
            receipt.acknowledgement = out.acknowledgement;
            receipt.damage = out.damage;
            receipt.added = out.added;
            receipt.changed = out.changed;
            static_assert(std::is_nothrow_move_assignable_v<Receipt>);
            last = std::move(receipt);
        }
        return e;
    };
    try {
        out.error = dispatch();
    } catch (const std::bad_alloc&) {
        out = {};
        out.error = Error::Limit;
    } catch (const std::invalid_argument&) {
        out = {};
        out.error = Error::Invalid;
    }
    if (!exchanging && found && out.error != Error::Denied && p.read && live &&
        p.document == doc().target().document && c.target.document == p.document &&
        area(paper()) <= p.max_pixels && (!p.region || contains(paper(), *p.region)))
        out.status = status(c.copy && c.copy == copy_id && p.owner == copy_owner, p);
    return out;
}

Outcome Controller::gui(const Permit& p, const Call& c) { return impl_->run(Client::Gui, p, c); }
Outcome Controller::cli(const Permit& p, const Call& c) { return impl_->run(Client::Cli, p, c); }
Outcome Controller::mcp(const Permit& p, const Call& c) { return impl_->run(Client::Mcp, p, c); }


namespace {
// Only compile-time catalog strings enter this serializer. Runtime prompts,
// model labels, paths and payloads never appear in embedded help.
void literal(std::string& json, std::string_view s) {
    json += '"';
    for (char c : s) {
        if (c == '"' || c == '\\') json += '\\';
        json += c;
    }
    json += '"';
}

constexpr auto input_definitions = R"defs({
 "empty":{"type":"object","additionalProperties":false},
 "id":{"type":"integer","minimum":1,"maximum":18446744073709551615},
 "counter":{"type":"integer","minimum":0,"maximum":18446744073709551615},
 "side":{"type":"integer","minimum":1,"maximum":32768},
 "stride":{"type":"integer","minimum":1,"maximum":32768,"default":1,"unit":"px"},
 "byte":{"type":"integer","minimum":0,"maximum":255},
 "coverage":{"type":"integer","minimum":0,"maximum":65535},
 "xy":{"type":"integer","minimum":0,"maximum":32767,"unit":"px"},
 "bounds":{"type":"array","minItems":4,"maxItems":4,"items":{"type":"integer","minimum":0,"maximum":32768},"order":["left","top","right","bottom"],"unit":"document-px-half-open"},
 "mask":{"type":"array","minItems":1,"maxItems":2073600,"items":{"$ref":"#/$defs/byte"},"order":"row-major","unit":"coverage/255"},
 "target":{"type":"object","required":["document","revision","layer"],"additionalProperties":false,"properties":{"document":{"$ref":"#/$defs/id"},"revision":{"$ref":"#/$defs/counter"},"layer":{"$ref":"#/$defs/counter"}}},
 "paper":{"type":"object","required":["width","height"],"additionalProperties":false,"properties":{"width":{"$ref":"#/$defs/side"},"height":{"$ref":"#/$defs/side"}},"unit":"px","maxPixels":16777216},
 "thumbnail":{"type":"object","additionalProperties":false,"properties":{"stride":{"$ref":"#/$defs/stride"},"region":{"$ref":"#/$defs/bounds"}},"sampling":"top-left nearest","defaultRegion":"whole-sheet"},
 "layer":{"type":"object","required":["layer"],"additionalProperties":false,"properties":{"layer":{"$ref":"#/$defs/id"}}},
 "flag":{"type":"object","required":["value"],"additionalProperties":false,"properties":{"value":{"type":"boolean"}}},
 "opacity":{"type":"object","required":["value"],"additionalProperties":false,"properties":{"value":{"$ref":"#/$defs/coverage","unit":"opacity/65535"}}},
 "point":{"type":"object","required":["x","y","pressure"],"additionalProperties":false,"properties":{"x":{"$ref":"#/$defs/xy"},"y":{"$ref":"#/$defs/xy"},"pressure":{"$ref":"#/$defs/coverage","unit":"calibrated","zero":"gap"}}},
 "points":{"type":"array","minItems":1,"maxItems":4096,"items":{"$ref":"#/$defs/point"}},
 "radius":{"type":"integer","minimum":1,"maximum":128,"default":1,"unit":"px"},
 "spacing":{"type":"integer","minimum":0,"maximum":128,"default":0,"unit":"px","zero":"max(1,radius/4)","limit":"radius"},
 "color":{"type":"object","required":["r","g","b"],"additionalProperties":false,"properties":{"r":{"$ref":"#/$defs/byte"},"g":{"$ref":"#/$defs/byte"},"b":{"$ref":"#/$defs/byte"}},"unit":"RGB8","scope":"working-copy brush only"},
 "stroke":{"type":"object","required":["points"],"additionalProperties":false,"properties":{"radius":{"$ref":"#/$defs/radius"},"spacing":{"$ref":"#/$defs/spacing"},"eraser":{"type":"boolean","default":false},"points":{"$ref":"#/$defs/points"},"color":{"$ref":"#/$defs/color"}},"if":{"required":["eraser"],"properties":{"eraser":{"const":true}}},"then":{"not":{"required":["color"]}},"omittedColor":"black","copyResult":"new layer above hidden source, explicit layer.select for continued drawing"},
 "rgba8":{"type":"array","minItems":4,"maxItems":4,"items":{"$ref":"#/$defs/byte"}},
 "raster":{"type":"object","required":["width","height","pixels"],"additionalProperties":false,"properties":{"width":{"$ref":"#/$defs/side"},"height":{"$ref":"#/$defs/side"},"pixels":{"type":"array","minItems":1,"maxItems":2073600,"items":{"$ref":"#/$defs/rgba8"}}},"order":"straight RGBA, row-major"},
 "patch":{"type":"object","required":["region","raster"],"additionalProperties":false,"properties":{"region":{"$ref":"#/$defs/bounds"},"raster":{"$ref":"#/$defs/raster"},"mask":{"$ref":"#/$defs/mask"}}},
 "context":{"type":"object","additionalProperties":false,"properties":{"scope":{"enum":["TextOnly","SelectedLayer","Rectangle","Mask"],"default":"SelectedLayer"},"region":{"$ref":"#/$defs/bounds"},"mask":{"$ref":"#/$defs/mask"}},
  "oneOf":[
   {"properties":{"scope":{"enum":["SelectedLayer","TextOnly"]}},"not":{"anyOf":[{"required":["region"]},{"required":["mask"]}]}},
   {"required":["scope","region"],"properties":{"scope":{"const":"Rectangle"}},"not":{"required":["mask"]}},
   {"required":["scope","region","mask"],"properties":{"scope":{"const":"Mask"}}}
  ]},
 "resolvedContext":{"type":"object","properties":{"scope":{"$ref":"#/$defs/context/properties/scope"},"region":{"$ref":"#/$defs/bounds"},"mask":{"$ref":"#/$defs/mask"}}},
 "label":{"type":"string","minLength":1,"maxUtf8Bytes":128},
 "setting":{"type":"object","additionalProperties":false,"required":["node","name","type","value"],"properties":{"node":{"type":"integer","minimum":0,"maximum":4294967295},"name":{"$ref":"#/$defs/label"},"type":{"enum":["int64","uint64","double","bool","string"]},"value":{"$ref":"#/$defs/value"}},"range":"ai.catalog",
  "oneOf":[
   {"properties":{"type":{"const":"int64"},"value":{"type":"integer","minimum":-9223372036854775808,"maximum":9223372036854775807}}},
   {"properties":{"type":{"const":"uint64"},"value":{"$ref":"#/$defs/counter"}}},
   {"properties":{"type":{"const":"double"},"value":{"type":"number"}}},
   {"properties":{"type":{"const":"bool"},"value":{"type":"boolean"}}},
   {"properties":{"type":{"const":"string"},"value":{"$ref":"#/$defs/label"}}}
  ]},
 "instruction":{"type":"object","additionalProperties":false,"required":["text","mode","path","model"],"properties":{"text":{"type":"string","minLength":1,"maxUtf8Bytes":16384},"mode":{"enum":["Consult","Redline","Collaborate","PartialEdit","FullRedraw","Generate"]},"path":{"enum":["CodexDirect","GptImage","ComfyUI"]},"model":{"$ref":"#/$defs/label"},"effort":{"$ref":"#/$defs/label"},"workflow":{"$ref":"#/$defs/label"},"context":{"$ref":"#/$defs/context"},"settings":{"type":"array","maxItems":1024,"items":{"$ref":"#/$defs/setting"},"default":[]}}},
 "send":{"type":"object","additionalProperties":false,"required":["request","catalog_revision","usage","send"],"properties":{"request":{"$ref":"#/$defs/id"},"catalog_revision":{"$ref":"#/$defs/id"},"usage":{"enum":["NoCharge","Quota"]},"send":{"const":true},"generate":{"type":"boolean","default":false},"quota":{"type":"boolean","default":false}}},
 "command":{"oneOf":[
  {"type":"object","additionalProperties":false,"required":["type","points"],"properties":{"type":{"enum":["Brush","Eraser"]},"radius":{"$ref":"#/$defs/radius"},"spacing":{"$ref":"#/$defs/spacing"},"points":{"$ref":"#/$defs/points"}}},
  {"type":"object","additionalProperties":false,"required":["type"],"properties":{"type":{"const":"NewLayer"}}},
  {"type":"object","additionalProperties":false,"required":["type","slot"],"properties":{"type":{"const":"SelectLayer"},"slot":{"type":"integer","minimum":1,"maximum":8}}},
  {"type":"object","additionalProperties":false,"required":["type","visible"],"properties":{"type":{"const":"Visibility"},"visible":{"type":"boolean"}}},
  {"type":"object","additionalProperties":false,"required":["type","value"],"properties":{"type":{"const":"Opacity"},"value":{"$ref":"#/$defs/coverage"}}}
 ]},
 "plan":{"type":"object","additionalProperties":false,"required":["commands"],"properties":{"region":{"$ref":"#/$defs/bounds"},"commands":{"type":"array","minItems":1,"maxItems":256,"items":{"$ref":"#/$defs/command"}}},"maxTotalPoints":4096,"maxWorkPixels":1048576,"maxLayers":8},
 "dab":{"type":"object","additionalProperties":false,"required":["x","y","radius","alpha"],"properties":{"x":{"$ref":"#/$defs/xy"},"y":{"$ref":"#/$defs/xy"},"radius":{"type":"integer","minimum":1,"maximum":511,"unit":"px"},"alpha":{"type":"integer","minimum":1,"maximum":65535,"unit":"coverage/65535"}}},
 "overlay":{"type":"object","additionalProperties":false,"required":["drawing"],"properties":{
  "region":{"$ref":"#/$defs/bounds"},"mask":{"$ref":"#/$defs/mask","items":{"enum":[0,255]}},
  "drawing":{"type":"object","required":["operations"],"additionalProperties":false,"properties":{
   "operations":{"type":"array","minItems":2,"maxItems":257,
    "prefixItems":[{"type":"object","required":["tool"],"additionalProperties":false,"properties":{"tool":{"const":"NewLayer"}}}],
    "items":{"type":"object","required":["tool","dab"],"additionalProperties":false,"properties":{"tool":{"enum":["Brush","Erase"]},"dab":{"$ref":"#/$defs/dab"}},"if":{"properties":{"tool":{"const":"Erase"}}},"then":{"properties":{"dab":{"properties":{"alpha":{"const":65535}}}}}}}}}
 },"maxWorkPixels":1048576,"eraser":"whole-stamp only"},
 "job":{"type":"object","additionalProperties":false,"required":["request"],"properties":{"request":{"$ref":"#/$defs/id"}}},
 "step":{"type":"object","additionalProperties":false,"required":["request"],"properties":{"request":{"$ref":"#/$defs/id"},"steps":{"type":"integer","minimum":1,"maximum":4352,"default":1,"unit":"point-or-command"}}},
 "compare":{"type":"object","additionalProperties":false,"required":["request"],"properties":{"request":{"$ref":"#/$defs/id"},"view":{"enum":["Original","Proposal","Difference"],"default":"Proposal"},"comments":{"type":"boolean","default":true},"stride":{"$ref":"#/$defs/stride"}}},
 "adopt":{"type":"object","additionalProperties":false,"required":["request","review","destination"],"properties":{"request":{"$ref":"#/$defs/id"},"review":{"$ref":"#/$defs/id"},"destination":{"enum":["Manuscript","WorkingCopy"]}}},
)defs";

constexpr auto provider_definitions = R"defs(
 "strings":{"type":"array","items":{"type":"string"}},
 "usage":{"enum":["NoCharge","Quota"]},
 "provider":{"enum":["None","CodexCLI","GPTImage","ComfyUI"]},
 "key":{"type":"object","properties":{"id":{"$ref":"#/$defs/counter"},"target":{"$ref":"#/$defs/target"},"provider":{"$ref":"#/$defs/provider"},"output":{"enum":["Text","Annotations","Tools","Image"]}}},
 "providerStatus":{"type":"object","properties":{"key":{"$ref":"#/$defs/key"},"phase":{"enum":["Idle","Prepared","Queued","Running","Completed","Failed","Cancelled"]},"failure":{"enum":["None","Offline","Rejected","Resource","Unknown","StopUnconfirmed"]},"percent":{"type":"integer","minimum":0,"maximum":100},"node":{"type":"integer"},"receipt":{"enum":["Unknown","NotAccepted","Stopped","Finished"]}}},
 "value":{"type":["integer","number","boolean","string"]},
 "port":{"type":"object","properties":{"node":{"type":"integer"},"name":{"type":"string"}}},
 "parameter":{"type":"object","properties":{"name":{"type":"string"},"initial":{"$ref":"#/$defs/value"},"editable":{"type":"boolean"},"minimum":{"$ref":"#/$defs/value"},"maximum":{"$ref":"#/$defs/value"},"choices":{"$ref":"#/$defs/strings"},"unit":{"type":"string"}}},
 "parameters":{"type":"array","items":{"$ref":"#/$defs/parameter"}},
 "workflow":{"type":"object","properties":{
  "id":{"type":"string"},"version":{"$ref":"#/$defs/counter"},"approved":{"type":"boolean"},
  "nodes":{"type":"array","items":{"type":"object","properties":{"id":{"type":"integer"},"type":{"type":"string"},"parameters":{"$ref":"#/$defs/parameters"}}}},
  "edges":{"type":"array","items":{"type":"object","properties":{"from":{"type":"integer"},"slot":{"type":"integer"},"to":{"$ref":"#/$defs/port"}}}},
  "model":{"$ref":"#/$defs/port"},"prompt":{"$ref":"#/$defs/port"},"image":{"$ref":"#/$defs/port"},"mask":{"$ref":"#/$defs/port"}}},
 "endpoint":{"type":"object","properties":{
  "destination":{"type":"string"},"image_tool":{"enum":["Unknown","Unavailable","Available"]},
  "models":{"type":"array","items":{"type":"object","properties":{"provider":{"$ref":"#/$defs/provider"},"id":{"type":"string"},"label":{"type":"string"},"usage":{"enum":["Unknown","Unmetered","Quota"]},"accepts_image":{"type":"boolean"},"accepts_mask":{"type":"boolean"},"efforts":{"$ref":"#/$defs/strings"},"default_effort":{"type":"string"},"parameters":{"$ref":"#/$defs/parameters"}}}},
  "types":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"inputs":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"type":{"type":"string"},"required":{"type":"boolean"}}}},"outputs":{"$ref":"#/$defs/strings"},"terminal":{"type":"boolean"}}}},
  "workflows":{"type":"array","items":{"$ref":"#/$defs/workflow"}}}},
 "offers":{"type":"object","properties":{"destination":{"type":"string"},"revision":{"$ref":"#/$defs/counter"},
  "models":{"type":"array","items":{"type":"object","properties":{"path":{"$ref":"#/$defs/instruction/properties/path"},"id":{"type":"string"},"name":{"type":"string"},"usage":{"$ref":"#/$defs/usage"},"accepts_images":{"type":"boolean"},"efforts":{"$ref":"#/$defs/strings"},"default_effort":{"type":"string"},"workflow":{"type":"string"},"usage_detail":{"type":"string"}}}}}},
 "promptReview":{"type":"object","properties":{"id":{"$ref":"#/$defs/id"},"text":{"type":"string"},"destination":{"type":"string"},"model_name":{"type":"string"},"catalog_revision":{"$ref":"#/$defs/id"},"usage":{"$ref":"#/$defs/usage"},"usage_detail":{"type":"string"},
  "options":{"type":"object","properties":{"target":{"$ref":"#/$defs/target"},"mode":{"$ref":"#/$defs/instruction/properties/mode"},"path":{"$ref":"#/$defs/instruction/properties/path"},"model":{"type":"string"},"effort":{"type":"string"},"workflow":{"type":"string"},"context":{"$ref":"#/$defs/resolvedContext"}}}}},
 "providerReview":{"type":"object","properties":{"key":{"$ref":"#/$defs/key"},"destination":{"type":"string"},"usage":{"enum":["Unmetered","Quota"]},"workflow_version":{"$ref":"#/$defs/counter"},"json":{"type":"string"},
  "request":{"type":"object","properties":{"provider":{"$ref":"#/$defs/provider"},"mode":{"enum":["Advice","Annotation","Edit","Generate"]},"target":{"$ref":"#/$defs/target"},"instruction":{"type":"string"},"model":{"type":"string"},"effort":{"type":"string"},"workflow":{"type":"string"},"settings":{"type":"array","items":{"$ref":"#/$defs/setting"}},"region":{"$ref":"#/$defs/bounds"},"mask":{"$ref":"#/$defs/mask"}}}}},
 "review":{"type":"object","properties":{"prompt":{"$ref":"#/$defs/promptReview"},"provider":{"$ref":"#/$defs/providerReview"}}},
)defs";

constexpr auto output_definitions = R"defs(
 "layerState":{"type":"object","properties":{"id":{"$ref":"#/$defs/id"},"visible":{"type":"boolean"},"opacity":{"$ref":"#/$defs/coverage"},"locked":{"type":"boolean"}}},
 "rgba16":{"type":"array","minItems":4,"maxItems":4,"items":{"$ref":"#/$defs/coverage"}},
 "state":{"type":"object","properties":{"target":{"$ref":"#/$defs/target"},"copy":{"$ref":"#/$defs/counter"},"width":{"type":"integer"},"height":{"type":"integer"},"layers":{"type":"integer"},"undo":{"type":"integer"},"redo":{"type":"integer"},"drawing":{"type":"boolean"},"last_sequence":{"$ref":"#/$defs/counter"},"phase":{"enum":["Idle","Prepared","Running","Paused","Received","Reviewed","Applied","Rejected","Cancelled","Failed"]},"request":{"$ref":"#/$defs/counter"},"source":{"$ref":"#/$defs/target"},"origin":{"enum":["Gui","Cli","Mcp"]},"can_compare":{"type":"boolean"},"percent":{"type":"integer","minimum":0,"maximum":100},"completed_commands":{"type":"integer"},"provider":{"$ref":"#/$defs/providerStatus"}}},
 "acknowledgement":{"type":"object","required":["sequence","operation","target","copy","request","undo","redo","phase"],"properties":{"sequence":{"$ref":"#/$defs/id"},"operation":{"type":"string"},"target":{"$ref":"#/$defs/target"},"copy":{"$ref":"#/$defs/counter"},"request":{"$ref":"#/$defs/counter"},"undo":{"type":"integer","minimum":0},"redo":{"type":"integer","minimum":0},"phase":{"$ref":"#/$defs/state/properties/phase"}}},
 "status":{"type":"object","required":["error","status"],"properties":{"error":{"type":"string"},"status":{"$ref":"#/$defs/state"},"provider_error":{"type":"string"},"problem_node":{"type":"integer"},"replayed":{"type":"boolean"},"acknowledgement":{"$ref":"#/$defs/acknowledgement"},"damage":{"$ref":"#/$defs/bounds"},"changed":{"type":"integer"},"added":{"$ref":"#/$defs/counter"}}},
 "layers":{"allOf":[{"$ref":"#/$defs/status"},{"properties":{"layers":{"type":"array","items":{"$ref":"#/$defs/layerState"}},"confirmation":{"$ref":"#/$defs/review"}}}]},
 "pixels":{"allOf":[{"$ref":"#/$defs/status"},{"properties":{"region":{"$ref":"#/$defs/bounds"},"width":{"type":"integer"},"height":{"type":"integer"},"pixels":{"type":"array","items":{"$ref":"#/$defs/rgba16"},"order":"row-major"}}}]},
 "comparison":{"allOf":[{"$ref":"#/$defs/pixels"},{"properties":{"approval":{"$ref":"#/$defs/adopt"},"answer":{"type":"string"},"comments":{"type":"array","items":{"type":"object","properties":{"x":{"$ref":"#/$defs/xy"},"y":{"$ref":"#/$defs/xy"},"text":{"type":"string"}}}}}}]},
 "catalog":{"allOf":[{"$ref":"#/$defs/status"},{"properties":{"offers":{"$ref":"#/$defs/offers"},"endpoint":{"$ref":"#/$defs/endpoint"}}}]},
 "confirmation":{"allOf":[{"$ref":"#/$defs/status"},{"properties":{"confirmation":{"$ref":"#/$defs/review"}}}]}
})defs";
} // namespace

std::string inventory_json() { return inventory_json({}); }

std::string inventory_json(OperationQuery query) {
    constexpr std::array rights{"read", "edit", "propose", "send", "adopt"};
    std::string json = R"meta({"module":"aihost","version":1,"language":"ja",
"binding":{"cpp":true,"guiAdapter":true,"cliAdapter":true,"mcpAdapter":true,"nativeGui":false,"productCli":false,"mcpTransport":false},
"device":"document","coordinateSystem":"top-left, x right, y down, px",
"limits":{"regionPixels":2073600,"previewPixels":2073600,"maxCopyCount":1},
"conflict":"文書・版・層を照合する。接触中は操作を予約しない。採用には再比較が必要",
"retry":"全入口で単調増加する受付番号。直近の同一操作は再実行しない。acknowledgement は実行直後、status は現在。受理不明時は照合する",
"sequence":{"scope":"one controller","read":0,"write":"greater than last_sequence","history":"last successful receipt only","durable":false},
"defaults":{"copy":"0=原稿、採用依頼番号=作業文書","region":"選択層全域","mask":"全域255","settings":"登録済み初期値","source":"依頼中のみ","approval":"等倍の提案表示のみ"},
"scope":{"Consult":["TextOnly","SelectedLayer","Rectangle"],"Redline":["SelectedLayer","Rectangle"],"Collaborate":["SelectedLayer","Rectangle"],"Generate":["TextOnly"],"PartialEdit":["Rectangle","Mask"],"FullRedraw":["SelectedLayer"]},
"routes":{"CodexDirect":["Consult","Redline","PartialEdit","FullRedraw","Collaborate"],"GptImage":["PartialEdit","FullRedraw","Generate"],"ComfyUI":["PartialEdit","FullRedraw","Generate"]},
"approval":{"ownerGrant":"owner+document+operation+max_pixels+optional region","baseline":"read","send":"key+destination+quota+generate","maxPacketsPerReview":1,"maxResultsPerReview":1,"region":"文書全体の操作は禁止。領域を省くと用紙全体として照合。指定外は切り詰めず拒否"},
"input":{"level":"calibrated document stroke","replay":"ai.direct","osInjection":false,"nativeEvents":"host-only","rawRecording":false,
 "ink.stroke":{"accept":true,"record":"undo-history","replay":"history.redo","pixels":true,"missingPressure":"reject","coordinates":"integer document px","pen":"synthetic calibrated","contact":"implicit begin and end, zero splits interpolation"},
 "ai.direct":{"accept":true,"record":"pending program","replay":"ai.replay","pixels":"isolated until ai.accept","layers":"proposal slots 1..8, flattened at review"},
 "pointer":{"accept":"trusted native C++ hook","record":false,"replay":false,"pixels":true,"pressure":"optional raw 0..1024","missingPressure":"gap on the session pen","hardwareTested":false}},
"media":{"illustration":"monochrome manuscript and separate selected-layer RGBA8 copy","comic":false,"webtoon":false,"animation":false,"indexedSprite":false,"roundTrip":false,"delivery":false},
"output":{"absent":"省略。対象、依頼、承認の番号0は無効","status":"現在の状態。権限がなければ空","damage":"再描画矩形。空なら更新なし","changed":"比較、採用、作業文書の再編集で計測。正本への一筆では未計測","pixels":"上から行優先、非乗算RGBA16。差分は各成分の絶対差"},
"responses":{"Text":"UTF-8 up to 4096 bytes","Annotations":"red line and anchored UTF-8 comment","Tools":"bounded drawing program or S3 stamps, FullRedraw requires a continuous brush path","Image":"one straight RGBA8 raster at exact reviewed extent"},
"unsupported":["rawInput","tilt","rotation","touch","wheel","gesture","button","rawTime","references","pressureMissingInBatch","pressureCurveHistory","colorHistory","paths","pages","panels","lettering","timeline","cells","project.save","project.open","export","externalExecution","key","palette","onionSkin","frameExposure","layerMask","compositeRgba","mixedGeneration"],
"hostOnly":{"native":["pen","pointer","capture_lost"],"owner":["bind","take_copy"],"queue":["progress","receive","fail","reconcile"],"inputTransport":false,"allowsInjection":false},
"start":["document.new","document.inspect","ink.stroke","document.preview","history.undo","history.redo"],
"call":{"type":"object","additionalProperties":false,"required":["operation","target","arguments"],"properties":{"operation":{"type":"string"},"version":{"const":1,"default":1},"target":{"$ref":"#/$defs/target"},"sequence":{"$ref":"#/$defs/counter","default":0},"copy":{"$ref":"#/$defs/counter","default":0},"arguments":{"type":"object"}}},
"$defs":)meta";
    json += input_definitions;
    json += provider_definitions;
    json += output_definitions;
    json += R"(,"errors":[)";
    for (const auto& p : problems) {
        if (&p != problems.data()) json += ',';
        json += R"({"code":)";
        literal(json, p.code);
        json += R"(,"recovery":)";
        literal(json, p.recovery);
        json += p.retryable ? R"(,"retryable":true})" : R"(,"retryable":false})";
    }
    const auto matches = [&](const OperationInfo& item) {
        return (query.name.empty() || query.name == item.name) &&
               (item.name.find(query.search) != std::string_view::npos ||
                item.description.find(query.search) != std::string_view::npos);
    };
    const auto count = static_cast<std::size_t>(std::ranges::count_if(registry, matches));
    const auto start = std::min(count, query.offset);
    const auto end = start + std::min(query.limit, count - start);
    json += R"(],"page":{"total":)" + std::to_string(count) + R"(,"offset":)" + std::to_string(start)
          + R"(,"count":)" + std::to_string(end - start) + R"(},"operations":[)";
    std::size_t index{};
    for (const auto& spec : operations()) {
        if (!matches(spec)) continue;
        if (index++ < start) continue;
        if (index > end) break;
        if (index > start + 1) json += ',';
        json += R"({"name":)";
        literal(json, spec.name);
        json += R"(,"description":)";
        literal(json, spec.description);
        json += R"(,"version":)" + std::to_string(spec.version);
        json += R"(,"permission":)";
        literal(json, rights[static_cast<std::size_t>(spec.right)]);
        json += spec.sequenced ? R"(,"sequenced":true)" : R"(,"sequenced":false)";
        json += R"(,"target":)";
        const auto id = spec.id;
        literal(json, id == Op::New ? "document,0,0" : id == Op::Inspect || id == Op::Catalog
            ? "document" : id == Op::Cancel || id == Op::Reject || id == Op::Hide ? "source" : "live");
        json += R"(,"surface":)";
        literal(json, id == Op::Patch ? "copy" : supports_copy(id) ? "either" : "manuscript");
        json += R"(,"history":)";
        literal(json, id == Op::Accept || id == Op::Stroke || id == Op::Patch ? "one"
            : id == Op::Undo ? "undo" : id == Op::Redo ? "redo" : "none");
        json += R"(,"retry":)";
        const bool echo = id == Op::Stroke || id == Op::Patch || id == Op::Direct || id == Op::Overlay ||
                          id == Op::Advance || id == Op::Replay || id == Op::Send || id == Op::Accept;
        literal(json, !spec.sequenced ? "query" : echo ? "latest_exact" : "inspect");
        json += R"(,"requires":)";
        switch (id) {
        case Op::New: literal(json, "原稿なし。版と層は0"); break;
        case Op::Inspect: case Op::Catalog: literal(json, "文書番号を指定。版と層は不問"); break;
        case Op::Send: literal(json, "Prepared。確定済みの経路、利用枠、宛先と同意が一致"); break;
        case Op::Prepare: literal(json, "依頼なし。ai.catalog の対応候補と範囲を明示"); break;
        case Op::Direct: case Op::Overlay: literal(json, "依頼なし。選択層に描画可能。送信不要"); break;
        case Op::Advance: literal(json, "Received。未処理の応答又は未完の命令列"); break;
        case Op::Replay: literal(json, "処理が完了した筆の命令列。旧比較を失効"); break;
        case Op::Pause: literal(json, "共同制作の応答待ち又は処理中"); break;
        case Op::Resume: literal(json, "Paused。元の版、層が一致"); break;
        case Op::Compare: literal(json, "can_compare が真。相談は Proposal の等倍だけ"); break;
        case Op::Accept: literal(json, "Reviewed。最新の approval が一致。作業文書は1件まで"); break;
        case Op::Hide: literal(json, "Reviewed。比較だけを閉じる"); break;
        case Op::Reject: literal(json, "Received 又は Reviewed。発行時の対象を指定"); break;
        case Op::Cancel: literal(json, "未終了の依頼。発行時の対象を指定"); break;
        case Op::Stroke: case Op::Patch: literal(json, "描画可能な選択層と許可内の範囲"); break;
        case Op::Undo: case Op::Redo: literal(json, "対象の履歴あり。変更層のロック解除が必要"); break;
        default: literal(json, "現在の対象を指定。接触中は保留せず拒否"); break;
        }
        json += R"(,"cancel":)";
        const bool cancellable = (spec.right == Right::Propose && id != Op::Cancel && id != Op::Reject)
                              || id == Op::Send;
        literal(json, cancellable ? "ai.cancel" : "none");
        json += R"(,"inputSchema":{"$ref":"#/$defs/)";
        json += spec.parameters;
        json += R"("},"outputSchema":{"$ref":"#/$defs/)";
        json += spec.result;
        json += R"("},"example":)";
        json += spec.example;
        json += '}';
    }
    return json + "]}";
}
} // namespace slopigment::studio::aihost
