// SPDX-License-Identifier: Apache-2.0
#include "modules/desktop/module.hpp"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::desktop {
namespace {
constexpr std::size_t index(Control control) {
    return static_cast<std::size_t>(control);
}

// Original 8 by 8 marks, in the same order as Control.
constexpr Item items[] = {
    {Role::Surface,    u8"描画キャンバス",   {0xfe,0x82,0x82,0x82,0x82,0xfe,0x28,0x44}},
    {Role::Tool,       u8"ブラシ",           {0x03,0x07,0x0e,0x1c,0x38,0x60,0x60,0xc0}},
    {Role::Tool,       u8"消しゴム",         {0x00,0x18,0x24,0x42,0xa1,0x52,0x3c,0x1f}},
    {Role::Tool,       u8"手のひら",         {0x10,0x54,0x55,0x55,0x81,0x41,0x22,0x1c}},
    {Role::Tool,       u8"スポイト",         {0x03,0x07,0x2e,0x18,0x24,0x48,0x70,0x80}},
    {Role::Button,     u8"道具の太さ",       {0x00,0x18,0x18,0x00,0x3c,0x7e,0x7e,0x3c}},
    {Role::Button,     u8"元に戻す",         {0x00,0x20,0x40,0xfe,0x41,0x21,0x02,0x3c}},
    {Role::Button,     u8"やり直す",         {0x00,0x04,0x02,0x7f,0x82,0x84,0x40,0x3c}},
    {Role::Disclosure, u8"作業パネル",       {0xff,0xa5,0xa5,0xa5,0xa5,0xa5,0xa5,0xff}},
    {Role::Button,     u8"描画色を選ぶ",     {0x3c,0x42,0xa5,0x81,0x99,0x85,0x42,0x3c}},
    {Role::Button,     u8"ナビゲーター",     {0x3c,0x42,0x99,0x99,0x42,0x3c,0x06,0x03}},
    {Role::Button,     u8"対象レイヤー",     {0x18,0x66,0x81,0x66,0x18,0x81,0x66,0x18}},
    {Role::Switch,     u8"左利き用の配置",   {0x18,0x18,0x42,0xff,0x42,0x18,0x18,0x00}},
    {Role::Disclosure, u8"アシスタント",     {0x7e,0x81,0xa5,0x81,0x99,0x81,0x7e,0x20}},
    {Role::TextField,  u8"依頼の入力欄",     {0x1c,0x08,0xe8,0x08,0xe8,0x08,0x1c,0x00}},
    {Role::CheckBox,   u8"送信内容を確認",   {0xe7,0x81,0x05,0x08,0x50,0x20,0x81,0xe7}},
    {Role::Button,     u8"確認した範囲を送信",{0x80,0xe0,0x9c,0x47,0x9c,0xe0,0x80,0x00}},
    {Role::Status,     u8"依頼の進捗",       {0x00,0x00,0xff,0xb9,0xb9,0xff,0x00,0x00}},
    {Role::Button,     u8"依頼を取り消す",   {0x7e,0x81,0xbd,0xbd,0xbd,0xbd,0x81,0x7e}},
    {Role::Button,     u8"依頼の状態を照合", {0x3c,0x42,0x81,0x98,0xf8,0x09,0x42,0x3c}},
    {Role::Button,     u8"結果を確認",       {0x00,0x7e,0x42,0x42,0xc3,0xbd,0x81,0xff}},
    {Role::Toggle,     u8"原画と提案を比較", {0x10,0xfe,0x96,0x96,0x96,0x96,0xfe,0x10}},
    {Role::Button,     u8"結果を却下",       {0x00,0x42,0x24,0x18,0x18,0x24,0x42,0x00}},
    {Role::Button,     u8"別の層に採用",     {0x00,0x01,0x02,0x44,0x28,0x10,0x00,0xff}},
};
static_assert(std::size(items) == control_count);

std::u8string_view phase_text(Phase phase) {
    switch (phase) {
    case Phase::Idle:        return u8"依頼なし";
    case Phase::Draft:       return u8"送信前・未確認";
    case Phase::Confirmed:   return u8"確認済み・未送信";
    case Phase::Running:     return u8"処理中";
    case Phase::Interrupted: return u8"応答なし・照合できます";
    case Phase::Recovering:  return u8"元の依頼を照合中";
    case Phase::Ready:       return u8"結果あり";
    case Phase::Applying:    return u8"採用を確認中";
    case Phase::Applied:     return u8"採用済み";
    case Phase::Rejected:    return u8"却下済み";
    case Phase::Cancelled:   return u8"取消済み";
    case Phase::Failed:      return u8"処理失敗";
    }
    return {};
}

bool valid_name(std::u8string_view name) {
    return name.size() <= 128 && name.find_first_not_of(u8' ') != name.npos
        && std::none_of(name.begin(), name.end(), [](char8_t c) { return c < 32 || c == 127; });
}

bool valid_scope(const SendScope& scope, int width, int height) {
    if (width <= 0 || height <= 0 || !scope.request || !scope.target.document || !scope.target.layer
        || !valid_name(scope.destination) || !valid_name(scope.model)) return false;
    if (scope.purpose != Purpose::Consult && scope.purpose != Purpose::Annotate
        && scope.purpose != Purpose::Edit) return false;
    if (!scope.region) return scope.purpose == Purpose::Consult;
    const auto r = *scope.region;
    return r.visible() && r.x >= 0 && r.y >= 0
        && r.width <= width - r.x && r.height <= height - r.y;
}

bool drafting(Phase phase) {
    return phase == Phase::Draft || phase == Phase::Confirmed;
}

bool pending(Phase phase) {
    return phase == Phase::Running || phase == Phase::Interrupted || phase == Phase::Recovering;
}
} // namespace

std::u8string SendScope::summary() const {
    std::u8string text;
    const auto number = [&](auto value) {
        const auto digits = std::to_string(value);
        text.append(digits.begin(), digits.end());
    };
    text += purpose == Purpose::Consult ? u8"相談" : purpose == Purpose::Annotate ? u8"注釈" : u8"編集";
    text += u8"　送信先 " + destination + u8"　モデル " + model;
    text += u8"　文書 "; number(target.document);
    text += u8"　版 "; number(target.revision);
    text += u8"　層 "; number(target.layer);
    if (region) {
        text += u8"　左 "; number(region->x);
        text += u8"　上 "; number(region->y);
        text += u8"　幅 "; number(region->width);
        text += u8"　高さ "; number(region->height);
        text += u8" 画素";
    } else {
        text += u8"　文章のみ";
    }
    return text;
}

bool Rect::contains(int px, int py) const {
    return px >= x && py >= y && std::int64_t(px) - x < width && std::int64_t(py) - y < height;
}

Rect Layout::bounds(Control control) const {
    return index(control) < controls.size() ? controls[index(control)] : Rect{};
}

std::optional<Control> Layout::hit_test(int x, int y) const {
    for (std::size_t i = 0; i < controls.size(); ++i)
        if (controls[i].contains(x, y)) return static_cast<Control>(i);
    return std::nullopt;
}

Workspace::Workspace(Viewport viewport, bool left_handed) : left_handed_(left_handed) {
    resize(viewport);
}

void Workspace::resize(Viewport viewport) {
    if (viewport.width <= 0 || viewport.height <= 0 || viewport.dpi < 48 || viewport.dpi > 768)
        throw std::invalid_argument("invalid workspace size or DPI");
    if (drawing()) pending_ = viewport;
    else arrange(viewport);
}

void Workspace::arrange(Viewport viewport) {
    const auto [width, height, dpi] = viewport;
    const auto px = [dpi](int dip) { return (dip * dpi + 95) / 96; };
    const int pad = px(4), button = px(48), rail = button + 2 * pad;
    const int rows = (height - pad) / (button + pad);
    layout_ = {};
    layout_.viewport = viewport;
    layout_.dot_px = px(3);
    layout_.text_px = px(16);
    layout_.focus_px = px(2);

    // Both paint and hit testing use the same snapped, mirrored rectangles.
    const auto box = [&](int x, int y, int w, int h) {
        return Rect{left_handed_ ? width - x - w : x, y, w, h};
    };
    const auto panel = [&](int x, int w, std::initializer_list<Control> controls) {
        const int columns = rows < static_cast<int>(controls.size()) ? 2 : 1;
        const int cell = (w - pad) / columns;
        int i = 0;
        for (auto control : controls) {
            const int dx = pad + (i % columns) * cell;
            const int dy = pad + (i / columns) * (button + pad);
            layout_.controls[index(control)] = box(x + dx, dy, cell - pad, button);
            ++i;
        }
        return box(x, 0, w, height);
    };

    const auto compact = {Control::Brush, Control::Eraser, Control::Size,
                          Control::Undo, Control::Redo, Control::Panels};
    const auto tools = {Control::Brush, Control::Eraser, Control::Hand, Control::Picker,
                        Control::Size, Control::Undo, Control::Redo, Control::Panels};
    int left = 0, right = width;
    const int budget = width / 2;
    if (budget >= 2 * rail && rows >= static_cast<int>(compact.size())) {
        // Only the side widths depend on the potential assistant size. Its space
        // belongs to the canvas until opened. Grow the two rails gradually.
        const int room = std::min(budget - 2 * rail, px(256));
        const int sides = budget - room;
        left = tucked_ ? rail : std::min(px(160), sides / 2);
        layout_.tools = panel(0, left, rows >= static_cast<int>(tools.size()) ? tools : compact);
        if (!tucked_) {
            const int inspector = std::min(px(192), sides - left);
            right -= inspector;
            layout_.inspector = panel(right, inspector, {Control::Color, Control::Navigator,
                                      Control::Layers, Control::LeftHand, Control::Assistant});
            if (room < px(128)) {
                layout_.controls[index(Control::Assistant)] = {};
            } else if (assistant_open_) {
                right -= room;
                layout_.assistant = panel(right, room, {Control::Prompt, Control::Scope,
                    Control::Send, Control::Progress, Control::Cancel, Control::Recover,
                    Control::Results, Control::Compare, Control::Reject, Control::Accept});
            }
        }
    }
    layout_.controls[index(Control::Canvas)] = box(left, 0, right - left, height);
    if (!layout_.bounds(focus_).visible()) focus_ = Control::Canvas;
    if (!layout_.assistant.visible()) leave_preview();
}

std::u8string_view Item::state() const {
    if (!detail.empty() && role != Role::Disclosure) return detail;
    switch (role) {
    case Role::Tool:       return checked ? u8"選択中" : u8"未選択";
    case Role::Switch:     return checked ? u8"左利き" : u8"右利き";
    case Role::Disclosure: return expanded ? u8"展開中" : u8"折りたたみ中";
    case Role::CheckBox:   return checked ? u8"確認済み" : u8"未確認";
    case Role::Toggle:     return checked ? u8"提案を表示" : u8"原画を表示";
    default:               return {};
    }
}

std::u8string_view Item::badge() const {
    if (unread) return u8"未読";
    return role == Role::Disclosure ? detail : u8"";
}

// A single gate for keyboard traversal, activation, and accessibility.
std::u8string_view Workspace::unavailable(Control control) const {
    if (drawing() && control != Control::Canvas && control != Control::Progress)
        return u8"ペンを離してください";
    switch (control) {
    case Control::Undo:
        if (!can_undo_) return u8"戻せる操作がありません";
        break;
    case Control::Redo:
        if (!can_redo_) return u8"やり直せる操作がありません";
        break;
    case Control::Scope:
    case Control::Send:
        if (!drafting(phase_)) return u8"送信できる下書きがありません";
        if (scope_->target != target_) return u8"対象が変わりました";
        if (control == Control::Send && phase_ != Phase::Confirmed) return u8"送信内容を確認してください";
        break;
    case Control::Cancel:
        if (!drafting(phase_) && !pending(phase_) && phase_ != Phase::Ready)
            return u8"取り消せる依頼がありません";
        break;
    case Control::Recover:
        if (phase_ == Phase::Recovering) return u8"照合中です";
        if (phase_ != Phase::Interrupted) return u8"照合の必要はありません";
        break;
    case Control::Reject:
    case Control::Compare:
    case Control::Accept:
        if (phase_ != Phase::Ready) return u8"結果がありません";
        if (control == Control::Reject) break;
        if (scope_->purpose == Purpose::Consult) return u8"相談の回答は文章のみです";
        if (target_.document != scope_->target.document || target_.layer != scope_->target.layer)
            return u8"文書または層が異なります";
        if (control == Control::Compare) break;
        if (check_proposal(target_, scope_->target, drawing()) != Verdict::Ready)
            return u8"版が異なります";
        if (locked_) return u8"層がロックされています";
        if (!comparing_) return u8"先に提案を表示してください";
        break;
    default: break;
    }
    return {};
}

std::optional<Item> Workspace::item(Control control) const {
    if (!layout_.bounds(control).visible()) return std::nullopt;
    auto result = items[index(control)];
    result.focused = control == focus_;
    result.unavailable = unavailable(control);
    result.checked = control == tool() || (control == Control::LeftHand && left_handed_)
        || (control == Control::Compare && comparing_)
        || (control == Control::Scope && scope_
            && (phase_ == Phase::Confirmed || scope_->request == last_sent_));
    result.expanded = (control == Control::Assistant && layout_.assistant.visible())
                   || (control == Control::Panels && !tucked_);
    const bool indicator = control == Control::Assistant
        || (control == Control::Panels && !layout_.bounds(Control::Assistant).visible());
    result.unread = unread_ && (indicator || control == Control::Results);
    if (control == Control::Progress || (indicator && phase_ != Phase::Idle)) {
        result.detail = phase_text(phase_);
        result.percent = percent_;
    }
    if (control == Control::Layers) result.detail = locked_ ? u8"ロック中" : u8"ロックなし";
    if (control == Control::Canvas && !layout_.bounds(tool()).visible())
        result.detail = items[index(tool())].name;
    if (control == held_) result.detail = u8"一時選択中";
    if (control == Control::Compare && phase_ == Phase::Ready && scope_->target != target_)
        result.detail = comparing_ ? u8"旧版の提案を表示" : u8"原画を表示・対象が異なります";
    return result;
}

void Workspace::leave_preview() {
    comparing_ = false;
    if (phase_ == Phase::Confirmed) phase_ = Phase::Draft;
}

Action Workspace::activate(Control control) {
    const auto entry = item(control);
    if (drawing() || !entry || !entry->focusable()) return Action::Ignored;
    const auto finish = [&](Phase next, Action action) {
        phase_ = next;
        comparing_ = unread_ = false;
        percent_.reset();
        focus_ = Control::Canvas;
        return action;
    };
    focus_ = control;
    switch (control) {
    case Control::Prompt:
        held_.reset();
        [[fallthrough]];
    case Control::Canvas:
        leave_preview();
        break;
    case Control::Brush:
    case Control::Eraser:
    case Control::Hand:
    case Control::Picker:
        held_.reset();
        tool_ = control;
        focus_ = Control::Canvas;
        leave_preview();
        break;
    case Control::LeftHand:
        left_handed_ = !left_handed_;
        arrange(layout_.viewport);
        break;
    case Control::Panels:
        tucked_ = !tucked_;
        focus_ = Control::Canvas;
        arrange(layout_.viewport);
        break;
    case Control::Assistant:
        assistant_open_ = !assistant_open_;
        arrange(layout_.viewport);
        break;
    case Control::Results:
        unread_ = false;
        return Action::ReviewResults;
    case Control::Scope:
        phase_ = phase_ == Phase::Draft ? Phase::Confirmed : Phase::Draft;
        break;
    case Control::Send:
        last_sent_ = scope_->request;
        phase_ = Phase::Running;
        focus_ = Control::Canvas;
        return Action::Send;
    case Control::Recover:
        phase_ = Phase::Recovering;
        unread_ = false;
        focus_ = Control::Canvas;
        return Action::Recover;
    case Control::Compare:
        comparing_ = !comparing_;
        unread_ = false;
        return Action::Compare;
    case Control::Reject: return finish(Phase::Rejected, Action::Reject);
    case Control::Cancel: return finish(Phase::Cancelled, drafting(phase_) ? Action::Handled : Action::Cancel);
    case Control::Accept: return finish(Phase::Applying, Action::Accept);
    case Control::Size:      return Action::AdjustSize;
    case Control::Undo:
    case Control::Redo:
        leave_preview();
        focus_ = Control::Canvas;
        return control == Control::Undo ? Action::Undo : Action::Redo;
    case Control::Color:     return Action::ChooseColor;
    case Control::Navigator: return Action::Navigate;
    case Control::Layers:    return Action::ChooseLayer;
    default: break;
    }
    return Action::Handled;
}

Action Workspace::press(int x, int y) {
    const auto control = layout_.hit_test(x, y);
    return control ? activate(*control) : Action::Ignored;
}

Action Workspace::hold(Control tool, bool down, bool pen) {
    if (tool != Control::Hand && tool != Control::Picker && tool != Control::Eraser)
        return Action::Ignored;
    if (!down) {
        if (held_ != tool || pen_held_ != pen || release_pending_) return Action::Ignored;
        if (drawing()) release_pending_ = true;
        else held_.reset();
    } else {
        if (drawing() || held_ || focus_ == Control::Prompt) return Action::Ignored;
        held_ = tool;
        pen_held_ = pen;
        focus_ = Control::Canvas;
        leave_preview();
    }
    return Action::Handled;
}

Action Workspace::pen_button(Control tool, bool down) {
    return hold(tool, down, true);
}

Action Workspace::key(Key key, bool down) {
    if (key == Key::Hand) return hold(Control::Hand, down, false);
    if (key == Key::Picker) return hold(Control::Picker, down, false);
    if (key == Key::TemporaryEraser) return hold(Control::Eraser, down, false);
    if (drawing() || !down) return Action::Ignored;
    if (key == Key::Next || key == Key::Previous) {
        const auto step = key == Key::Next ? 1 : control_count - 1;
        auto i = index(focus_);
        for (;;) {
            i = (i + step) % control_count;
            const auto candidate = static_cast<Control>(i);
            if (const auto entry = item(candidate); entry && entry->focusable()) {
                focus_ = candidate;
                break;
            }
        }
        return Action::Handled;
    }
    if (key == Key::Escape) {
        held_.reset();
        return activate(Control::Canvas);
    }
    if (focus_ == Control::Prompt) return Action::Ignored;
    switch (key) {
    case Key::Activate: return activate(focus_);
    case Key::Panels:   return activate(Control::Panels);
    case Key::Brush:    return activate(Control::Brush);
    case Key::Eraser:   return activate(Control::Eraser);
    case Key::Undo:     return activate(Control::Undo);
    case Key::Redo:     return activate(Control::Redo);
    case Key::Compare:  return activate(Control::Compare);
    case Key::Reject:   return activate(Control::Reject);
    case Key::Recover:  return activate(Control::Recover);
    default:            return Action::Ignored;
    }
}

void Workspace::set_history(bool can_undo, bool can_redo) {
    can_undo_ = can_undo;
    can_redo_ = can_redo;
}

bool Workspace::prepare(SendScope scope, int width, int height) {
    if (drawing() || pending(phase_) || phase_ == Phase::Ready || phase_ == Phase::Applying)
        return false;
    // Even an invalid replacement must revoke a previously confirmed draft.
    phase_ = Phase::Idle;
    scope_.reset();
    percent_.reset();
    if (scope.request <= last_sent_ || scope.target != target_ || !valid_scope(scope, width, height))
        return false;
    scope_ = std::move(scope);
    phase_ = Phase::Draft;
    return true;
}

bool Workspace::restore(SendScope scope, int width, int height, std::optional<int> percent) {
    if (drawing() || phase_ != Phase::Idle || last_sent_ || scope.target.document != target_.document
        || (percent && (*percent < 0 || *percent > 100)) || !valid_scope(scope, width, height))
        return false;
    last_sent_ = scope.request;
    scope_ = std::move(scope);
    percent_ = percent;
    phase_ = Phase::Interrupted;
    return true;
}

bool Workspace::report(std::uint64_t request, Report report, int percent) {
    if (!scope_ || scope_->request != request) return false;
    if (phase_ == Phase::Applying) {
        if (report == Report::Applied) phase_ = Phase::Applied;
        else if (report == Report::ApplyFailed) {
            phase_ = Phase::Ready;
            unread_ = true;
        } else return false;
        return true;
    }
    if (phase_ != Phase::Running && phase_ != Phase::Recovering) return false;
    switch (report) {
    case Report::Progress:
        if (percent < 0 || percent > 100 || (percent_ && percent < *percent_)) return false;
        percent_ = percent;
        phase_ = Phase::Running;
        break;
    case Report::Interrupted:
        phase_ = Phase::Interrupted;
        break;
    case Report::Ready:
        phase_ = Phase::Ready;
        percent_ = 100;
        unread_ = true;
        break;
    case Report::Failed:
        phase_ = Phase::Failed;
        percent_.reset();
        break;
    default: return false;
    }
    return true;
}

bool Workspace::set_target(Target target, bool locked) {
    if (drawing() || !target.document || !target.layer) return false;
    if (target.document != target_.document) set_history(false, false);
    if (target_ != target || locked_ != locked) leave_preview();
    target_ = target;
    locked_ = locked;
    return true;
}

bool Workspace::route(const InkEvent& event) {
    if (event.event == Event::Begin) {
        if (drawing() || !target_.layer || locked_ || !event.sample.contact
            || tool() == Control::Hand || tool() == Control::Picker) return false;
        owner_ = event.pointer;
        leave_preview();
        focus_ = Control::Canvas;
        return true;
    }
    if (owner_ != event.pointer) return false;
    if (event.event == Event::Move) return event.sample.contact;
    if (event.event != Event::End && event.event != Event::Cancel) return false;
    owner_.reset();
    if (release_pending_ || event.event == Event::Cancel) held_.reset();
    release_pending_ = false;
    if (pending_) {
        arrange(*pending_);
        pending_.reset();
    }
    return true;
}

std::optional<InkEvent> Workspace::capture_lost() {
    held_.reset();
    if (!owner_) return std::nullopt;
    const InkEvent cancel{Event::Cancel, *owner_, {}};
    if (!route(cancel)) return std::nullopt;
    return cancel;
}

namespace {
// Compact captions for the prototype. The full Japanese names stay in Item.
constexpr std::string_view captions[] = {
    "", "BRUSH", "ERASER", "HAND", "PICKER", "SIZE", "UNDO", "REDO", "PANELS",
    "COLOR", "VIEW", "LAYER", "LEFT HAND", "AI",
    "PROMPT", "CHECK SCOPE", "SEND", "STATUS", "CANCEL", "RECOVER", "RESULTS",
    "COMPARE", "REJECT", "ACCEPT"
};
static_assert(std::size(captions) == control_count);

constexpr std::string_view phases[] = {
    "IDLE", "DRAFT", "CHECKED", "RUNNING", "INTERRUPTED", "RECOVERING",
    "READY", "APPLYING", "APPLIED", "REJECTED", "CANCELLED", "FAILED"
};
static_assert(std::size(phases) == static_cast<std::size_t>(Phase::Failed) + 1);

// Original five-bit rows, seven rows per letter. Space is a blank cell.
constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr Glyph letters[] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, // A B
    {15,16,16,16,16,16,15}, {30,17,17,17,17,17,30}, // C D
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16}, // E F
    {15,16,16,19,17,17,15}, {17,17,17,31,17,17,17}, // G H
    {14, 4, 4, 4, 4, 4,14}, { 7, 2, 2, 2, 2,18,12}, // I J
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31}, // K L
    {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17}, // M N
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16}, // O P
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17}, // Q R
    {15,16,16,14, 1, 1,30}, {31, 4, 4, 4, 4, 4, 4}, // S T
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10, 4}, // U V
    {17,17,17,21,21,21,10}, {17,17,10, 4,10,17,17}, // W X
    {17,17,10, 4, 4, 4, 4}, {31, 1, 2, 4, 8,16,31}, // Y Z
    {14,17,19,21,25,17,14}, { 4,12, 4, 4, 4, 4,14}, // 0 1
    {14,17, 1, 2, 4, 8,31}, {30, 1, 1,14, 1, 1,30}, // 2 3
    { 2, 6,10,18,31, 2, 2}, {31,16,16,30, 1, 1,30}, // 4 5
    {14,16,16,30,17,17,14}, {31, 1, 2, 4, 8, 8, 8}, // 6 7
    {14,17,17,14,17,17,14}, {14,17,17,15, 1, 1,14}  // 8 9
};
static_assert(std::size(letters) == alphabet.size());

struct Surface {
    std::span<std::uint32_t> pixels;
    const Layout& layout;

    void fill(Rect r, std::uint32_t color = Palette::ink) const {
        const auto width = static_cast<std::size_t>(layout.viewport.width);
        for (int y = r.y; y < r.y + r.height; ++y) {
            const auto offset = static_cast<std::size_t>(y) * width + static_cast<std::size_t>(r.x);
            std::fill_n(pixels.data() + offset, r.width, color);
        }
    }

    // Snap shared edges, so a fractional text scale cannot accumulate rounding
    // errors. The icon height is always an exact multiple of eight.
    void stamp(int x, int y, int height, const Glyph& glyph, int columns) const {
        const auto edge = [height](int i) { return i * height / 8; };
        for (int row = 0; row < 8; ++row) {
            const auto bits = glyph[static_cast<std::size_t>(row)];
            for (int col = 0; col < columns; ++col) {
                if (!(bits & (1 << (columns - 1 - col)))) continue;
                fill({x + edge(col), y + edge(row), edge(col + 1) - edge(col), edge(row + 1) - edge(row)});
            }
        }
    }

    void text(int x, int y, std::string_view line) const {
        for (char c : line) {
            const auto i = alphabet.find(c);
            if (i != alphabet.npos) stamp(x, y, layout.text_px, letters[i], 5);
            x += 6 * layout.text_px / 8;
        }
    }

    void progress(Rect bar, int percent) const {
        // Keep the end ticks separate from the fill. Even a short bar must
        // distinguish 0 from 1 percent and 99 from 100 percent.
        const int tick = bar.height;
        const int extent = bar.width - 2 * tick;
        const int filled = percent == 0 ? 0 : std::max(1, extent * percent / 100);
        fill({bar.x, bar.y - tick, tick, 2 * tick});
        fill({bar.x + bar.width - tick, bar.y - tick, tick, 2 * tick});
        fill({bar.x + tick, bar.y, extent, tick}, Palette::panel);
        fill({bar.x + tick, bar.y, filled, tick});
    }

    void button(Rect r, const Item& item, std::string_view label, LayerId layer, bool locked) const {
        const int f = layout.focus_px, dot = layout.dot_px;
        const int margin = (r.height - 8 * dot) / 2;
        const int right = r.x + r.width, bottom = r.y + r.height;
        if (item.focused) {
            fill(r);
            fill({r.x + f, r.y + f, r.width - 2 * f, r.height - 2 * f}, item.fill());
        } else {
            fill(r, item.fill());
        }

        // Count whole cells. The last letter needs no trailing space.
        const int em = layout.text_px, advance = 6 * em / 8;
        const int tx = r.x + r.height - f;
        const int room = right - margin - tx;
        const auto cells = static_cast<std::size_t>(std::max(0, room + advance - 5 * em / 8) / advance);
        std::string_view lower;
        char numbered[32] = "LAYER ";
        if (layer) {
            const auto end = std::to_chars(numbered + 6, std::end(numbered), layer).ptr;
            label = {numbered, end};
            if (label.size() > cells) label.remove_prefix(6);
            if (label.size() > cells) {
                const auto split = (label.size() + 1) / 2;
                lower = label.substr(split);
                label = label.substr(0, split);
            }
        }
        const bool fits = label.size() <= cells;
        const int gx = r.x + (fits ? margin : (r.width - 8 * dot) / 2);
        stamp(gx, r.y + margin, 8 * dot, item.glyph, 8);
        if (fits) {
            const int ty = r.y + (r.height - 7 * em / 8 - (lower.empty() ? 0 : em)) / 2;
            text(tx, ty, label);
            if (!lower.empty()) text(tx, ty + em, lower);
        }

        // Keep independent marks inside the border, outside the icon and text.
        const int gap = margin - f;
        const int line = std::min(f, gap / 2);
        const int by = bottom - margin + gap / 2;
        if (item.checked) fill({gx, by, 8 * dot, line});
        if (layer && !fits) {
            // Never display a prefix or suffix as if it were the complete ID.
            for (int i : {-2, 0, 2}) fill({gx + 4 * dot + i * line, by, line, line});
        }
        if (item.percent) progress({r.x + margin, by, r.width - 2 * margin, line}, *item.percent);

        const int size = std::min(4 * f, gap);
        const int bx = right - margin + (gap - size) / 2;
        const int top = r.y + f + (gap - size) / 2;
        if (item.unread) fill({bx, top, size, size});
        if (item.role == Role::Disclosure) {
            const int mid = r.y + (r.height - size) / 2;
            fill({bx, mid + (size - line) / 2, size, line});
            if (!item.expanded) fill({bx + (size - line) / 2, mid, line, size});
        }
        if (locked) {
            fill({bx, top + size / 2, size, size - size / 2});
            fill({bx + size / 4, top, size - 2 * (size / 4), size / 2});
            if (size >= 6) fill({bx + size / 3, top + line, size - 2 * (size / 3),
                                 size / 2 - line}, item.fill());
        }
        if (!item.enabled()) {
            for (int i = 0; i <= size - line; ++i)
                fill({bx + i, bottom - f - line - i, line, line});
        }
    }
};
} // namespace

bool Workspace::render(std::span<std::uint32_t> pixels, Paper paper) const {
    const auto width = static_cast<std::size_t>(layout_.viewport.width);
    if (pixels.size() / width < static_cast<std::size_t>(layout_.viewport.height)) return false;
    const Surface out{pixels, layout_};
    const auto canvas = layout_.canvas();
    if (paper == Paper::White) out.fill(canvas, Palette::paper);
    for (auto panel : {layout_.tools, layout_.inspector, layout_.assistant})
        out.fill(panel, Palette::panel);

    // Indicate canvas focus in the gutters, even when paper is already painted.
    if (focus_ == Control::Canvas) {
        const int f = layout_.focus_px;
        if (canvas.x > 0) out.fill({canvas.x - f, 0, f, canvas.height});
        if (canvas.x + canvas.width < layout_.viewport.width)
            out.fill({canvas.x + canvas.width, 0, f, canvas.height});
    }
    for (std::size_t i = 1; i < control_count; ++i) {
        const auto control = static_cast<Control>(i);
        const auto entry = item(control);
        if (!entry) continue;
        const auto label = control == Control::Progress ? phases[static_cast<std::size_t>(phase_)] : captions[i];
        const bool layers = control == Control::Layers;
        out.button(layout_.bounds(control), *entry, label, layers ? target_.layer : 0, layers && locked_);
    }
    return true;
}

} // namespace slopigment::studio::desktop
