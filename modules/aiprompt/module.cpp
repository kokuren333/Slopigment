// SPDX-License-Identifier: Apache-2.0
#include "modules/aiprompt/module.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstring>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::aiprompt {
namespace {

constexpr char32_t invalid = 0x110000;

// Consume one Unicode scalar, rejecting truncated and non-shortest sequences.
char32_t decode(std::string_view s, std::size_t& pos) {
    const auto lead = static_cast<unsigned char>(s[pos++]);
    if (lead < 0x80) return lead;
    if (lead < 0xc2 || lead > 0xf4) return invalid;
    const int extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    char32_t value = lead & (0x3fu >> extra);
    for (int i = 0; i < extra; ++i) {
        if (pos == s.size()) return invalid;
        const auto byte = static_cast<unsigned char>(s[pos++]);
        if ((byte & 0xc0) != 0x80) return invalid;
        value = (value << 6) | (byte & 0x3f);
    }
    if ((extra == 2 && value < 0x800) || (extra == 3 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return invalid;
    return value;
}

bool extender(char32_t c) {
    return (c >= 0x300 && c <= 0x36f) || c == 0x3099 || c == 0x309a ||
           c == 0xff9e || c == 0xff9f || (c >= 0xfe00 && c <= 0xfe0f) ||
           (c >= 0xe0100 && c <= 0xe01ef) || (c >= 0x1f3fb && c <= 0x1f3ff);
}

bool whitespace(char32_t c) {
    return c <= 0x20 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x202f || c == 0x205f || c == 0x3000;
}

enum class Content { Invalid, Blank, Present };

Content inspect(std::string_view s, bool multiline) {
    auto result = Content::Blank;
    for (std::size_t pos = 0; pos < s.size();) {
        const auto c = decode(s, pos);
        if (multiline && c == '\n') continue;
        if (c == invalid || c < 0x20 || (c >= 0x7f && c <= 0x9f) ||
            c == 0x061c || c == 0x200e || c == 0x200f ||
            (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) ||
            c == 0xfeff) return Content::Invalid;
        if (c == 0xad || (c >= 0x200b && c <= 0x200d) || c == 0x2060) {
            if (!multiline) return Content::Invalid;
            continue;
        }
        if (!whitespace(c) && !extender(c)) result = Content::Present;
    }
    return result;
}

// Editing stops in already validated text. Keep kana voicing, variation
// selectors and joined emoji with their base, without crossing a line break.
bool boundary(std::string_view s, std::size_t pos) {
    if (pos > s.size()) return false;
    if (pos == 0 || pos == s.size()) return true;
    if ((static_cast<unsigned char>(s[pos]) & 0xc0) == 0x80) return false;
    if (s[pos] == '\n' || s[pos - 1] == '\n') return true;
    std::size_t previous = pos - 1;
    while ((static_cast<unsigned char>(s[previous]) & 0xc0) == 0x80) --previous;
    const auto c = decode(s, pos);
    return !extender(c) && c != 0x200d && decode(s, previous) != 0x200d;
}

std::size_t step(std::string_view s, std::size_t pos, bool backward) {
    if (backward) {
        while (pos && !boundary(s, --pos)) {}
    } else {
        while (pos < s.size() && !boundary(s, ++pos)) {}
    }
    return pos;
}

std::size_t line_start(std::string_view s, std::size_t pos) {
    if (!pos) return 0;
    const auto newline = s.rfind('\n', pos - 1);
    return newline == s.npos ? 0 : newline + 1;
}

std::size_t line_end(std::string_view s, std::size_t pos) {
    return std::min(s.find('\n', pos), s.size());
}

std::size_t adjacent_line(std::string_view s, std::size_t pos, bool up) {
    const auto start = line_start(s, pos);
    const auto end = line_end(s, pos);
    if ((up && !start) || (!up && end == s.size())) return pos;
    auto dest = up ? line_start(s, start - 1) : end + 1;
    const auto limit = line_end(s, dest);
    for (auto i = start; i < pos && dest < limit; i = step(s, i, false))
        dest = step(s, dest, false);
    return dest;
}

} // namespace

bool PromptEditor::select(std::size_t anchor, std::size_t caret) {
    if (composing_ || !boundary(text_, anchor) || !boundary(text_, caret)) return false;
    selection_ = {anchor, caret};
    return true;
}

bool PromptEditor::move(Move direction, bool extend) {
    const auto [anchor, caret] = selection_;
    auto pos = caret;
    switch (direction) {
    case Move::Left:
    case Move::Right:
        if (!extend && anchor != caret)
            pos = direction == Move::Left ? std::min(anchor, caret) : std::max(anchor, caret);
        else
            pos = step(text_, caret, direction == Move::Left);
        break;
    case Move::Home: pos = line_start(text_, caret); break;
    case Move::End: pos = line_end(text_, caret); break;
    case Move::Up:
    case Move::Down: pos = adjacent_line(text_, caret, direction == Move::Up); break;
    default: return false;
    }
    return select(extend ? anchor : pos, pos);
}

bool PromptEditor::replace(std::size_t first, std::size_t last, std::string_view input) {
    const auto previous = review_; // input may borrow from the current review
    draft_changed();
    const auto remaining = max_text_bytes - (text_.size() - (last - first));
    if (input.size() > 2 * remaining) return false;
    std::string normalized;
    normalized.reserve(std::min(remaining, input.size()));
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (normalized.size() == remaining) return false;
        if (input[i] == '\r') {
            if (i + 1 < input.size() && input[i + 1] == '\n') ++i;
            normalized += '\n';
        } else {
            normalized += input[i];
        }
    }
    if (inspect(normalized, true) == Content::Invalid) return false;
    text_.replace(first, last - first, normalized);
    auto pos = first + normalized.size();
    if (!boundary(text_, pos)) pos = step(text_, pos, false);
    selection_ = {pos, pos};
    return true;
}

bool PromptEditor::set_text(std::string_view input) {
    return !composing_ && replace(0, text_.size(), input);
}

bool PromptEditor::has_content() const { return inspect(text_, true) == Content::Present; }

bool PromptEditor::insert(std::string_view input) {
    const auto [first, last] = std::minmax(selection_.anchor, selection_.caret);
    return !composing_ && replace(first, last, input);
}

bool PromptEditor::erase(bool backward) {
    if (composing_) return false;
    auto [a, b] = selection_;
    if (a == b) a = step(text_, b, backward);
    return a != b && replace(std::min(a, b), std::max(a, b), {});
}

bool PromptEditor::backspace() { return erase(true); }
bool PromptEditor::erase_forward() { return erase(false); }

bool PromptEditor::begin_composition() {
    if (composing_) return false;
    draft_changed();
    composing_ = true;
    return true;
}

bool PromptEditor::commit_composition(std::string_view input) {
    if (!composing_ || input.empty()) return false;
    const auto [first, last] = std::minmax(selection_.anchor, selection_.caret);
    if (!replace(first, last, input)) return false;
    composing_ = false;
    return true;
}

bool PromptEditor::cancel_composition() {
    return std::exchange(composing_, false);
}

namespace {

bool label(std::string_view s) {
    return s.size() <= 128 && inspect(s, false) == Content::Present;
}

bool valid_catalog(const Catalog& catalog) {
    if (!label(catalog.destination) || !catalog.revision || catalog.models.size() > 512)
        return false;
    for (auto it = catalog.models.begin(); it != catalog.models.end(); ++it) {
        const auto& m = *it;
        if (!label(m.id) || !label(m.name) || m.efforts.size() > 32) return false;
        if (!m.usage_detail.empty() && !label(m.usage_detail)) return false;
        if (m.path != Path::CodexDirect && m.path != Path::GptImage && m.path != Path::ComfyUI)
            return false;
        if (m.path == Path::ComfyUI ? !label(m.workflow) : !m.workflow.empty()) return false;
        if (m.usage != Usage::Unknown && m.usage != Usage::NoCharge &&
            m.usage != Usage::Quota && m.usage != Usage::Paid) return false;
        if (std::any_of(catalog.models.begin(), it, [&](const Model& prior) {
                return prior.path == m.path && prior.id == m.id && prior.workflow == m.workflow;
            })) return false;
        for (auto e = m.efforts.begin(); e != m.efforts.end(); ++e)
            if (!label(*e) || std::find(m.efforts.begin(), e, *e) != e) return false;
        if (!m.default_effort.empty() &&
            std::find(m.efforts.begin(), m.efforts.end(), m.default_effort) == m.efforts.end())
            return false;
    }
    return true;
}

bool compatible(Mode mode, Path path, Scope scope) {
    const bool direct = path == Path::CodexDirect;
    const bool generation = path == Path::GptImage || path == Path::ComfyUI;
    switch (mode) {
    case Mode::Consult: return direct;
    case Mode::Redline:
    case Mode::Collaborate: return direct && scope != Scope::TextOnly;
    case Mode::PartialEdit:
        return (direct || generation) && (scope == Scope::Rectangle || scope == Scope::Mask);
    case Mode::FullRedraw: return (direct || generation) && scope == Scope::SelectedLayer;
    case Mode::Generate: return generation;
    }
    return false;
}

const Model* selected_model(const Catalog& catalog, const Options& o) {
    if (!compatible(o.mode, o.path, o.context.scope)) return nullptr;
    for (const auto& m : catalog.models) {
        if (m.path != o.path || m.id != o.model || m.workflow != o.workflow) continue;
        if (m.usage == Usage::Unknown || (!m.accepts_images && o.context.scope != Scope::TextOnly))
            return nullptr;
        if (m.efforts.empty() ? !o.effort.empty() :
            std::find(m.efforts.begin(), m.efforts.end(), o.effort) == m.efforts.end())
            return nullptr;
        return &m;
    }
    return nullptr;
}

bool has_coverage(std::span<const std::uint8_t> mask) {
    // Sparse selections may start at the bottom of a large page. Check full
    // blocks against a shared zero block without allocating a second mask.
    static constexpr std::array<std::uint8_t, 4096> zeros{};
    while (mask.size() >= zeros.size()) {
        if (std::memcmp(mask.data(), zeros.data(), zeros.size()) != 0) return true;
        mask = mask.subspan(zeros.size());
    }
    return std::any_of(mask.begin(), mask.end(), [](auto v) { return v != 0; });
}

bool valid_context(Target target, const Context& c) {
    if (!target.document || !target.layer || c.references.size() > PromptEditor::max_references)
        return false;
    for (auto it = c.references.begin(); it != c.references.end(); ++it) {
        if (!*it || *it == target.layer || std::find(c.references.begin(), it, *it) != it)
            return false;
    }
    const auto b = c.region;
    switch (c.scope) {
    case Scope::TextOnly:
    case Scope::SelectedLayer:
        return !b.left && !b.top && !b.right && !b.bottom && c.mask.empty() &&
               (c.scope != Scope::TextOnly || c.references.empty());
    case Scope::Rectangle:
    case Scope::Mask:
        if (b.empty() || b.left < 0 || b.top < 0) return false;
        if (c.scope == Scope::Rectangle) return c.mask.empty();
        return c.mask.size() <= PromptEditor::max_pixels &&
               c.mask.size() == std::uint64_t(b.right - b.left) * std::uint64_t(b.bottom - b.top) &&
               has_coverage(c.mask);
    }
    return false;
}

bool visible(const LayerModel& layers, LayerId layer) {
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto info = layers.layer_at(i);
        if (info.id == layer) return info.visible && info.opacity != 0;
    }
    return false;
}

bool ready(const core::Document& doc, Target target, Mode mode, const Context& c, Bounds b) {
    if (check_proposal(doc.target(), target, doc.drawing()) != Verdict::Ready) return false;
    if (mode != Mode::Consult && doc.check(target) != Verdict::Ready) return false;
    if (c.scope == Scope::TextOnly) return true;
    const auto& layers = doc.layers();
    if (b.right > layers.width() || b.bottom > layers.height()) return false;
    if (c.scope == Scope::SelectedLayer &&
        (b.right != layers.width() || b.bottom != layers.height())) return false;
    const auto area = std::uint64_t(b.right - b.left) * std::uint64_t(b.bottom - b.top);
    if (area > PromptEditor::max_pixels / (1 + c.references.size())) return false;
    return visible(layers, target.layer) &&
           std::all_of(c.references.begin(), c.references.end(),
                       [&](LayerId id) { return visible(layers, id); });
}

bool ready(const core::Document& doc, const Options& o) {
    return ready(doc, o.target, o.mode, o.context, o.context.region);
}

void append_pixels(Plane& plane, const LayerModel& layers, const Context& context, std::size_t count) {
    const core::LayerPixels layer(layers, plane.layer);
    const auto b = context.region;
    const auto width = std::size_t(b.right - b.left);
    const auto start = plane.alpha.size();
    int x = b.left + static_cast<int>(start % width);
    int y = b.top + static_cast<int>(start / width);
    for (auto i = start; i < start + count; ++i) {
        const unsigned weight = context.mask.empty() ? 255u : context.mask[i];
        const auto value = weight ? (layer.pixel(x, y).a * weight + 127u) / 255u : 0u;
        plane.alpha.push_back(static_cast<std::uint16_t>(value));
        if (++x == b.right) {
            x = b.left;
            ++y;
        }
    }
}

RequestId next_id() {
    static std::atomic<RequestId> next{1};
    auto id = next.load(std::memory_order_relaxed);
    while (id && !next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed)) {}
    return id; // zero permanently closes issuance after the last unsigned ID
}

} // namespace

bool PromptEditor::matches(RequestId id) const {
    return review_ && review_->id == id;
}

bool PromptEditor::outstanding() const {
    return phase_ == Phase::Running || phase_ == Phase::Paused ||
           phase_ == Phase::Interrupted || phase_ == Phase::Cancelling;
}

void PromptEditor::draft_changed() {
    // After handoff, edits belong to the next draft. Keep the job addressable
    // by its original ID until it is known to have finished or stopped.
    edited_during_job_ = outstanding();
    if (edited_during_job_) return;
    phase_ = Phase::Draft;
    partial_.clear();
    review_.reset();
    percent_.reset();
}

bool PromptEditor::set_catalog(const Catalog& catalog) {
    draft_changed();
    options_ = {};
    const bool valid = valid_catalog(catalog);
    catalog_ = valid ? catalog : Catalog{};
    return valid;
}

bool PromptEditor::configure(const Options& options) {
    const auto previous = review_; // options may be part of the review
    draft_changed();
    const bool valid = valid_context(options.target, options.context) && selected_model(catalog_, options);
    options_ = valid ? options : Options{};
    return valid;
}

RequestId PromptEditor::prepare(const core::Document& doc) {
    if (outstanding() || composing_) return 0;
    draft_changed();
    const auto* model = selected_model(catalog_, options_);
    if (!model || !has_content()) return 0;
    auto frozen = options_;
    if (frozen.context.scope == Scope::SelectedLayer)
        frozen.context.region = {0, 0, doc.layers().width(), doc.layers().height()};
    if (!ready(doc, frozen)) return 0;
    const auto id = next_id();
    if (!id) return 0;
    review_ = std::make_shared<const Review>(Review{
        id, text_, std::move(frozen), catalog_.destination, model->name, catalog_.revision,
        model->usage, model->usage_detail
    });
    phase_ = Phase::Reviewing;
    return id;
}

bool PromptEditor::approve(RequestId id, Consent consent) {
    if (!matches(id)) return false;
    if (!consent.send || consent.accepted_usage != review_->usage) {
        if (phase_ == Phase::Approved || phase_ == Phase::Collecting) (void)cancel(id);
        return false;
    }
    if (phase_ != Phase::Reviewing) return false;
    phase_ = Phase::Approved;
    return true;
}

std::shared_ptr<const Request> PromptEditor::dispatch(RequestId id, const core::Document& doc) {
    return dispatch_step(id, doc, max_pixels);
}

std::shared_ptr<const Request> PromptEditor::dispatch_step(
    RequestId id, const core::Document& doc, std::size_t budget) {
    if (!matches(id) || !budget || (phase_ != Phase::Approved && phase_ != Phase::Collecting))
        return {};
    const auto& o = review_->options;
    if (!ready(doc, o)) {
        draft_changed();
        return {};
    }
    const auto& c = o.context;
    if (c.scope != Scope::TextOnly) {
        const auto b = c.region;
        const auto area = std::size_t(b.right - b.left) * std::size_t(b.bottom - b.top);
        partial_.reserve(1 + c.references.size());
        for (std::size_t i = 0; i <= c.references.size(); ++i) {
            if (partial_.size() == i)
                partial_.push_back({i ? c.references[i - 1] : o.target.layer, {}});
            auto& plane = partial_[i];
            const auto remaining = area - plane.alpha.size();
            if (!remaining) continue;
            if (budget) {
                plane.alpha.reserve(area);
                const auto count = std::min(budget, remaining);
                append_pixels(plane, doc.layers(), c, count);
                budget -= count;
            }
            if (plane.alpha.size() != area) {
                phase_ = Phase::Collecting;
                return {};
            }
        }
    }
    auto snapshot = std::make_shared<const Request>(review_, std::move(partial_));
    phase_ = Phase::Running;
    return snapshot;
}

bool PromptEditor::progress(RequestId id, int percent) {
    if (!matches(id) || phase_ != Phase::Running || percent < 0 || percent > 100 ||
        (percent_ && percent <= *percent_)) return false;
    percent_ = percent;
    return true;
}

bool PromptEditor::pause(RequestId id) {
    if (!matches(id) || phase_ != Phase::Running ||
        review_->options.mode != Mode::Collaborate) return false;
    phase_ = Phase::Paused;
    return true;
}

bool PromptEditor::resume(RequestId id) {
    if (!matches(id) || phase_ != Phase::Paused) return false;
    phase_ = Phase::Running;
    return true;
}

bool PromptEditor::cancel(RequestId id) {
    if (!matches(id)) return false;
    if (phase_ == Phase::Reviewing || phase_ == Phase::Approved || phase_ == Phase::Collecting) {
        partial_.clear();
        phase_ = Phase::Cancelled;
    } else if (outstanding() && phase_ != Phase::Cancelling) {
        phase_ = Phase::Cancelling;
    } else {
        return false;
    }
    return true;
}

bool PromptEditor::report(RequestId id, Target source, Report event) {
    if (!matches(id) || source != review_->options.target || !outstanding()) return false;
    if (phase_ == Phase::Cancelling) {
        if (event != Report::Stopped) return false;
        phase_ = Phase::Cancelled;
        return true;
    }
    switch (event) {
    case Report::Interrupted:
        if (phase_ != Phase::Running) return false;
        phase_ = Phase::Interrupted;
        return true;
    case Report::StillRunning:
        if (phase_ != Phase::Interrupted) return false;
        phase_ = Phase::Running;
        return true;
    case Report::Failed:
        phase_ = Phase::Failed;
        return true;
    case Report::Completed:
        if (phase_ == Phase::Paused) return false;
        phase_ = Phase::Completed;
        percent_ = 100;
        return true;
    case Report::Stopped:
        return false;
    }
    return false;
}

RequestId PromptEditor::retry(RequestId id, const core::Document& doc) {
    if (!matches(id) || edited_during_job_ ||
        (phase_ != Phase::Cancelled && phase_ != Phase::Failed)) return 0;
    return prepare(doc);
}

namespace {

constexpr Choice<Intent> intents[] = {
    {Intent::Existing, "existing", "現在の原稿"},
    {Intent::Blank, "blank", "新しい白紙（画像なし）"}
};
constexpr Choice<Medium> media[] = {
    {Medium::Illustration, "illustration", "イラスト"},
    {Medium::Comic, "comic", "漫画・Webtoon"},
    {Medium::Animation, "animation", "通常アニメーション"},
    {Medium::PixelArt, "pixel_art", "ドット絵"}
};
constexpr Choice<Mode> modes[] = {
    {Mode::Consult, "consult", "相談（読み取りのみ）"},
    {Mode::Redline, "redline", "赤ペン添削"},
    {Mode::PartialEdit, "partial_edit", "部分修正"},
    {Mode::FullRedraw, "full_redraw", "全面描き直し"},
    {Mode::Collaborate, "collaborate", "共同制作"},
    {Mode::Generate, "generate", "画像生成"}
};
constexpr Choice<DraftRoute> routes[] = {
    {{Workflow::Direct, Path::CodexDirect}, "codex", "Codex（相談・直接描画）"},
    {{Workflow::Generated, Path::GptImage}, "gpt_image", "画像生成（GPT Image）"},
    {{Workflow::Generated, Path::ComfyUI}, "comfy", "画像生成（ComfyUI）"},
    {{Workflow::Mixed, Path::GptImage}, "codex_gpt_image", "併用（Codex 直接描画 ＋ GPT Image）"},
    {{Workflow::Mixed, Path::ComfyUI}, "codex_comfy", "併用（Codex 直接描画 ＋ ComfyUI）"}
};
constexpr Choice<Scope> scopes[] = {
    {Scope::SelectedLayer, "selected_layer", "選択層全体"},
    {Scope::TextOnly, "text_only", "文章のみ"},
    {Scope::Rectangle, "rectangle", "指定矩形"},
    {Scope::Mask, "mask", "選択マスク"}
};
constexpr Choice<DraftError> errors[] = {
    {DraftError::Cancelled, "cancelled", "下書きを取り消しました。"},
    {DraftError::NativeFailure, "native_failure", "入力欄を利用できません。開き直してください。"},
    {DraftError::Composing, "composing", "文字の変換を確定または中止してください。"},
    {DraftError::InvalidText, "invalid_text", "文字と長さを確認してください。改行を含め UTF-8 で 16 KiB までです。"},
    {DraftError::EmptyText, "empty_text", "指示文を入力してください。"},
    {DraftError::InvalidMedium, "invalid_medium", "作品の種類を選んでください。"},
    {DraftError::InvalidMode, "invalid_mode", "モードを選んでください。"},
    {DraftError::InvalidRoute, "invalid_route", "処理方法を選んでください。併用は専用の項目から選べます。"},
    {DraftError::Unavailable, "unavailable", "この方法または対象は使えません。候補を更新してください。"},
    {DraftError::InvalidTarget, "invalid_target", "新しい白紙または現在の原稿の対象を選んでください。"},
    {DraftError::Stale, "stale", "対象が変わりました。原稿の版と選択層を確認し、開き直してください。"},
    {DraftError::Busy, "busy", "描画を終えてから対象を確認してください。"},
    {DraftError::InvalidExtent, "invalid_extent", "白紙の幅と高さは半角数字で 1 〜 32768 画素にしてください。"},
    {DraftError::InvalidScope, "invalid_scope", "範囲、マスク、参照層、表示とロックを確認してください。"},
    {DraftError::Incompatible, "incompatible", "モード、処理方法、対象の組み合わせを変更してください。"}
};

constexpr int max_side = 32768; // Canvas
constexpr auto max_id = std::numeric_limits<std::uint64_t>::max();
constexpr DraftParameter parameters[] = {
    {"text", "utf8", "指示文(&T)", "always", "bytes_lf", 1, PromptEditor::max_text_bytes},
    {"medium", "enum", "作品の種類(&K)", "always", {}},
    {"mode", "enum", "モード(&M)", "always", {}},
    {"route", "enum", "処理方法(&P)", "always", {}},
    {"intent", "enum", "対象(&A)", "always", {}},
    {"width", "int", "幅（画素）(&W)", "blank", "px", 1, max_side},
    {"height", "int", "高さ（画素）(&H)", "blank", "px", 1, max_side},
    {"document", "uint64", "原稿 ID", "existing", {}, 1, max_id},
    {"revision", "uint64", "版", "existing", {}, 0, max_id},
    {"layer", "uint64", "選択層 ID", "existing", {}, 1, max_id},
    {"scope_id", "uint64", "範囲 ID", "existing", {}, 1, max_id}
};
constexpr DraftParameter context_parameters[] = {
    {"scope", "enum", "対象範囲", "always", {}},
    {"region", "Bounds", "矩形（右端と下端を含まない）", "rectangle|mask", "document_px", 0, max_side},
    {"mask", "uint8[]", "行順の被覆率", "mask", "coverage", 0, 255},
    {"references", "uint64[]", "参照層 ID（明示順）", "optional", "layers", 0,
     PromptEditor::max_references, "empty"}
};
constexpr auto native_limit = 2 * PromptEditor::max_text_bytes;
constexpr DraftParameter replacement_parameters[] = {
    {"text", "utf16", "置換前の本文", "always", "utf16_units", 0, native_limit},
    {"first", "size_t", "選択の始点", "always", "utf16_units", 0, native_limit},
    {"last", "size_t", "選択の終点", "always", "utf16_units", 0, native_limit},
    {"insertion", "utf16", "挿入する文字列", "always", "utf16_units", 0, native_limit},
    {"max_units", "size_t", "置換後の上限", "optional", "utf16_units_crlf", 0,
     std::numeric_limits<std::size_t>::max(), "32768"}
};

template<class T, std::size_t N>
const Choice<T>* find_choice(const Choice<T> (&table)[N], T value) {
    for (const auto& option : table)
        if (option.value == value) return &option;
    return nullptr;
}

// Explicit lengths also cover embedded NULs. Never replace a damaged pair.
std::optional<std::string> from_utf16(std::u16string_view text) {
    constexpr auto limit = PromptEditor::max_text_bytes;
    if (text.size() > 2 * limit) return {};
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        char32_t cp = text[i];
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) return {};
            cp = 0x10000 + ((cp - 0xd800) << 10) + (text[i] - 0xdc00);
        } else if (cp >= 0xdc00 && cp <= 0xdfff) {
            return {};
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else {
            if (cp < 0x800) {
                out += static_cast<char>(0xc0 | (cp >> 6));
            } else {
                if (cp < 0x10000) {
                    out += static_cast<char>(0xe0 | (cp >> 12));
                } else {
                    out += static_cast<char>(0xf0 | (cp >> 18));
                    out += static_cast<char>(0x80 | ((cp >> 12) & 63));
                }
                out += static_cast<char>(0x80 | ((cp >> 6) & 63));
            }
            out += static_cast<char>(0x80 | (cp & 63));
        }
        if (out.size() > 2 * limit) return {};
    }
    return out;
}

std::u16string to_utf16(std::string_view normalized) {
    std::u16string out;
    out.reserve(normalized.size());
    for (std::size_t pos = 0; pos < normalized.size();) {
        auto cp = decode(normalized, pos);
        if (cp == invalid || !cp) throw std::invalid_argument("invalid display text");
        if (cp == '\n') out += u'\r';
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out += static_cast<char16_t>(0xd800 + (cp >> 10));
            cp = 0xdc00 + (cp & 1023);
        }
        out += static_cast<char16_t>(cp);
    }
    return out;
}

std::optional<std::size_t> byte_position(std::u16string_view text, std::size_t offset) {
    if (offset > text.size() ||
        (offset && offset < text.size() && text[offset - 1] == u'\r' && text[offset] == u'\n'))
        return {};
    const auto prefix = from_utf16(text.substr(0, offset));
    if (!prefix) return {};
    // The editor validates the complete string. Only CRLF shrinks in UTF-8.
    auto bytes = prefix->size();
    for (std::size_t i = 1; i < offset; ++i)
        if (text[i - 1] == u'\r' && text[i] == u'\n') --bytes;
    return bytes;
}

int extent(std::u16string_view text) {
    if (text.empty() || text.size() > 5) return 0;
    int value = 0;
    for (auto c : text) {
        if (c < u'0' || c > u'9') return 0;
        value = value * 10 + (c - u'0');
    }
    return value;
}

bool supports(Mode mode, DraftRoute route, Intent intent, Scope scope) {
    if (!find_choice(routes, route) || !find_choice(scopes, scope)) return false;
    if (intent == Intent::Blank) {
        if (scope != Scope::TextOnly) return false;
        return mode == (route.workflow == Workflow::Generated ? Mode::Generate : Mode::Collaborate);
    }
    if (intent != Intent::Existing || !compatible(mode, route.path, scope)) return false;
    // Both operations must be legal for precisely the same input scope.
    return route.workflow != Workflow::Mixed || compatible(mode, Path::CodexDirect, scope);
}

bool in_range(int index, std::size_t count) {
    return index >= 0 && static_cast<std::size_t>(index) < count;
}

} // namespace

std::string_view draft_message(DraftError error) {
    const auto* item = find_choice(errors, error);
    return item ? item->label : "下書きを確認してください。";
}

const ReplacementOperation& replacement_operation() {
    static constexpr ReplacementOperation op{
        "aiprompt.text.replace_utf16", 1, "選択を置き換え、改行を CRLF に統一します。",
        "bool,NativeText{text,first,last}",
        "文字、選択位置または長さが不正な場合は変更なし。境界と上限を確認して再試行してください。",
        replacement_parameters, u"青い花", u"鳥", 2, 3, native_limit, replace_utf16
    };
    return op;
}

std::span<const EditorOperation> editor_operations() {
    using P = PromptEditor;
    using A = EditorAccess;
    using Arg = DraftParameter;
    static constexpr Arg selection_args[] = {
        {"anchor", "size_t", "選択起点", "always", "utf8_bytes", 0, P::max_text_bytes},
        {"caret", "size_t", "選択終点", "always", "utf8_bytes", 0, P::max_text_bytes}
    };
    static constexpr Arg move_args[] = {
        {"direction", "Move", "移動方向", "always", {}},
        {"extend", "bool", "範囲を広げる", "optional", {}, 0, 1, "false"}
    };
    static constexpr Arg text[] = {{"text", "utf8", "本文", "always", "bytes_lf", 0, P::max_text_bytes}};
    static constexpr Arg commit[] = {{"text", "utf8", "確定文字", "always", "bytes_lf", 1, P::max_text_bytes}};
    static constexpr Arg catalog[] = {{"catalog", "Catalog", "実行先の候補", "host", "models", 0, 512}};
    static constexpr Arg options[] = {{"options", "Options", "対象と処理の設定", "always", {}}};
    static constexpr Arg doc{"document", "core::Document", "現在の原稿", "host", {}};
    static constexpr Arg id{"id", "uint64", "確認番号", "always", {}, 1, max_id};
    static constexpr Arg document[] = {doc}, request[] = {id}, checked[] = {id, doc};
    static constexpr Arg approval[] = {id, {"consent", "Consent", "送信と利用枠の同意", "host", {}}};
    static constexpr Arg step[] = {id, doc, {"budget", "size_t", "取得量", "always", "px", 1,
                                             std::numeric_limits<std::size_t>::max()}};
    static constexpr Arg progress[] = {id, {"percent", "int", "進捗", "always", "%", 0, 100}};
    static constexpr Arg report[] = {id, {"source", "Target", "依頼時の対象", "host", {}},
                                         {"event", "Report", "確認済みの状態", "host", {}}};
    static constexpr EditorOperation actions[] = {
        {"aiprompt.text", "本文を読む", A::Query, {}, &P::text},
        {"aiprompt.selection", "選択位置を読む", A::Query, {}, &P::selection},
        {"aiprompt.select", "選択位置を指定する", A::EditDraft, selection_args, &P::select},
        {"aiprompt.move", "入力位置を移動する", A::EditDraft, move_args, &P::move},
        {"aiprompt.set_text", "本文を入れ替える", A::EditDraft, text, &P::set_text},
        {"aiprompt.insert", "選択を置き換える", A::EditDraft, text, &P::insert},
        {"aiprompt.backspace", "選択または直前を削除する", A::EditDraft, {}, &P::backspace},
        {"aiprompt.erase_forward", "選択または直後を削除する", A::EditDraft, {}, &P::erase_forward},
        {"aiprompt.composing", "変換中か調べる", A::Query, {}, &P::composing},
        {"aiprompt.begin_composition", "変換を始める", A::EditDraft, {}, &P::begin_composition},
        {"aiprompt.commit_composition", "変換を確定する", A::EditDraft, commit, &P::commit_composition},
        {"aiprompt.cancel_composition", "変換を中止する", A::EditDraft, {}, &P::cancel_composition},
        {"aiprompt.set_catalog", "候補を更新し設定を解除する", A::EditDraft, catalog, &P::set_catalog},
        {"aiprompt.catalog", "候補を読む", A::Query, {}, &P::catalog},
        {"aiprompt.configure", "対象と処理を選ぶ", A::EditDraft, options, &P::configure},
        {"aiprompt.options", "現在の設定を読む", A::Query, {}, &P::options},
        {"aiprompt.prepare", "確認内容を固定する", A::Prepare, document, &P::prepare},
        {"aiprompt.review", "確認内容を読む", A::Query, {}, &P::review},
        {"aiprompt.approve", "同意を照合または撤回する", A::Grant, approval, &P::approve},
        {"aiprompt.dispatch", "承認済みの依頼を一括で取り出す", A::Collect, checked, &P::dispatch},
        {"aiprompt.dispatch_step", "承認済みの依頼を分割して取り出す", A::Collect, step, &P::dispatch_step},
        {"aiprompt.phase", "処理状態を読む", A::Query, {}, &P::phase},
        {"aiprompt.percent", "進捗を読む", A::Query, {}, &P::percent},
        {"aiprompt.progress", "進捗を更新する", A::Job, progress, &P::progress},
        {"aiprompt.pause", "共同制作を一時停止する", A::Job, request, &P::pause},
        {"aiprompt.resume", "共同制作を再開する", A::Job, request, &P::resume},
        {"aiprompt.cancel", "依頼を取り消す", A::Job, request, &P::cancel},
        {"aiprompt.report", "届いた状態を照合する", A::Job, report, &P::report},
        {"aiprompt.retry", "確認からやり直す", A::Prepare, checked, &P::retry}
    };
    return actions;
}

const DraftOperation& draft_operation() {
    constexpr bool native_win32 = false;
    static constexpr DraftOperation op{
        "aiprompt.draft", 1, "制作の指示と対象を検査し、下書きを返します。",
        "Draft{fields,text,context}|DraftError",
        "画素の取得・文書の更新・承認・送信なし。破棄可能。再試行時も現在の対象と候補を照合します。",
        parameters, intents, media, modes, routes, scopes, context_parameters,
        PromptEditor::max_pixels, errors,
        {Intent::Blank, Medium::Illustration, Mode::Collaborate,
         {Workflow::Direct, Path::CodexDirect}, {}, 0, 257, 129},
        "港を見下ろす丘を描く。\n手前に小さな風車を置く。", supports, validate_draft,
        read_draft_form, native_win32
    };
    return op;
}

DraftResult validate_draft(const DraftHost& host, const DraftFields& f, std::string_view text) {
    if (!find_choice(media, f.medium)) return DraftError::InvalidMedium;
    if (!f.mode || !find_choice(modes, *f.mode)) return DraftError::InvalidMode;
    if (!find_choice(routes, f.route)) return DraftError::InvalidRoute;
    if (std::count(host.routes.begin(), host.routes.end(), f.route) != 1)
        return DraftError::Unavailable;

    PromptEditor editor;
    if (!editor.set_text(text)) return DraftError::InvalidText;
    if (!editor.has_content()) return DraftError::EmptyText;

    if (f.intent == Intent::Blank) {
        if (f.target != Target{} || f.scope_id) return DraftError::InvalidTarget;
        if (!host.offer_blank) return DraftError::Unavailable;
        if (f.width < 1 || f.width > max_side || f.height < 1 || f.height > max_side)
            return DraftError::InvalidExtent;
        if (!supports(*f.mode, f.route, f.intent, Scope::TextOnly)) return DraftError::Incompatible;
        return Draft{f, std::string(editor.text()), {Scope::TextOnly, {}, {}, {}}};
    }

    if (f.intent != Intent::Existing || !host.document || !f.scope_id || f.width || f.height ||
        !f.target.document || !f.target.layer) return DraftError::InvalidTarget;
    const ScopeOffer* selected = nullptr;
    for (const auto& offer : host.scopes) {
        if (offer.id != f.scope_id) continue;
        if (selected) return DraftError::InvalidScope;
        selected = &offer;
    }
    if (!selected) return DraftError::Unavailable;
    const auto& doc = *host.document;
    if (selected->target != f.target || f.target != doc.target()) return DraftError::Stale;
    if (doc.drawing()) return DraftError::Busy;
    const auto& c = selected->context;
    if (!valid_context(f.target, c)) return DraftError::InvalidScope;
    if (!supports(*f.mode, f.route, f.intent, c.scope)) return DraftError::Incompatible;
    const auto b = c.scope == Scope::SelectedLayer
        ? Bounds{0, 0, doc.layers().width(), doc.layers().height()} : c.region;
    if (!ready(doc, f.target, *f.mode, c, b)) return DraftError::InvalidScope;
    return Draft{f, std::string(editor.text()), c};
}

DraftResult read_draft_form(const DraftHost& host, const DraftForm& form) {
    if (form.composing) return DraftError::Composing;
    const auto& op = draft_operation();
    if (!in_range(form.medium, op.media.size())) return DraftError::InvalidMedium;
    if (!in_range(form.mode, op.modes.size())) return DraftError::InvalidMode;
    if (!in_range(form.route, host.routes.size())) return DraftError::InvalidRoute;
    DraftFields fields;
    fields.medium = op.media[static_cast<std::size_t>(form.medium)].value;
    fields.mode = op.modes[static_cast<std::size_t>(form.mode)].value;
    fields.route = host.routes[static_cast<std::size_t>(form.route)];
    if (form.target == 0) {
        fields.intent = Intent::Blank;
        fields.width = extent(form.width);
        fields.height = extent(form.height);
    } else {
        if (form.target < 1 || !in_range(form.target - 1, host.scopes.size()) ||
            !form.width.empty() || !form.height.empty()) return DraftError::InvalidTarget;
        const auto& offer = host.scopes[static_cast<std::size_t>(form.target - 1)];
        fields.intent = Intent::Existing;
        fields.target = offer.target;
        fields.scope_id = offer.id;
    }
    auto text = from_utf16(form.text);
    if (!text) return DraftError::InvalidText;
    return op.invoke(host, fields, *text);
}

bool replace_utf16(NativeText& buffer, std::u16string_view insertion, std::size_t max_units) {
    const auto text = from_utf16(buffer.text);
    const auto input = from_utf16(insertion);
    if (!text || !input) return false;
    const auto first = byte_position(buffer.text, buffer.first);
    const auto last = byte_position(buffer.text, buffer.last);
    PromptEditor editor;
    if (!first || !last || !editor.set_text(*text) || !editor.select(*first, *last) ||
        !editor.insert(*input)) return false;
    auto converted = to_utf16(editor.text());
    if (converted.size() > max_units) return false;
    const auto pos = editor.selection().caret;
    const auto caret = pos == editor.text().size() ? converted.size()
        : to_utf16(editor.text().substr(0, pos)).size();
    buffer = {std::move(converted), caret, caret};
    return true;
}

} // namespace slopigment::studio::aiprompt
