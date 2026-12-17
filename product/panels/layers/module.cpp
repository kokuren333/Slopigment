// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/detail.hpp"
#include "product/workbench/detail.hpp"
#include "layers_guide.hpp"

namespace slopigment::studio::dockui::layers {
namespace {
using E = surface::Event;
constexpr bool valid(Origin origin) {
    return origin == Origin::Human || origin == Origin::Assistant || origin == Origin::Automation;
}
Result handled(bool changed = false) { return {true,changed,Verdict::Ready,{}}; }
Result failure(Verdict verdict) {
    if (verdict == Verdict::Busy) return {true,false,verdict,u8"操作中です。終了後にお試しください"};
    if (verdict == Verdict::Stale) return {true,false,verdict,u8"表示を更新して対象を確認してください"};
    return {true,false,Verdict::Invalid,u8"レイヤーと操作の指定を確認してください"};
}
int slide(Rect track, int x) {
    const int last = track.width - 1;
    const auto offset = std::clamp<std::int64_t>(std::int64_t{x}-track.x, 0, last);
    return static_cast<int>((offset*65535 + last/2)/last);
}
} // namespace

std::string_view operation_guide() noexcept { return guide; }

Verdict readiness(const Context& c, Target expected) {
    if (&c.session != &c.workspace.session()) return Verdict::Invalid;
    const auto& doc = c.session.document();
    const auto context = check_proposal(doc.target(), c.target, false);
    if (context != Verdict::Ready) return context;
    return check_proposal(doc.target(), expected,
        c.busy || doc.drawing() || c.session.workspace().drawing() || c.workspace.captured() ||
        c.workspace.pending() || c.workspace.menu());
}

std::size_t selected_index(const LayerModel& stack) {
    for (std::size_t n = stack.layer_count()-1; n; --n)
        if (stack.layer_at(n).id == stack.selected_id()) return n;
    return 0;
}

void LayerPanel::Impl::attach(std::uint64_t id) {
    if (document == id) return;
    *this = Impl{};
    document = id;
}

const Binding* LayerPanel::Impl::find(Id id) const {
    for (const auto& b : items) if (b.hit.id == id) return &b;
    return nullptr;
}

Result LayerPanel::Impl::dispatch(Context& c, Command cmd) {
    if (!valid(cmd.origin) || cmd.version != guide_version) return failure(Verdict::Invalid);
    if (const auto v = readiness(c, cmd.expected); v != Verdict::Ready) return failure(v);
    attach(cmd.expected.document);
    const auto name = cmd.operation;
    const auto value = cmd.value;
    if (name == op::page || name == op::source || name == op::mode ||
        name == op::mask || name == op::clip) {
        if (cmd.layer || value < 0) return failure(Verdict::Invalid);
        if (name == op::page) {
            if (shown != cmd.expected || !capacity) return failure(Verdict::Stale);
            const auto next = static_cast<std::size_t>(value);
            if (next > (count-1)/capacity) return failure(Verdict::Invalid);
            const bool changed = page != next;
            page = next;
            outdated |= changed;
            return handled(changed);
        }

        auto next = preview;
        if (name == op::source && value <= 1) next.source = static_cast<Source>(value);
        else if (name == op::mode && value <= 2) next.mode = static_cast<blend::Mode>(value);
        else if (name == op::mask && value <= 4) next.mask = static_cast<Mask>(value);
        else if (name == op::clip && value <= 1) next.clip = value != 0;
        else return failure(Verdict::Invalid);
        if (next.source == Source::InkPair && selected_index(c.session.document().layers()) == 1) {
            if (name == op::clip && next.clip) return failure(Verdict::Invalid);
            next.clip = false;
        }
        const bool changed = preview != next;
        preview = next;
        outdated |= changed;
        return {true,changed,Verdict::Ready,u8"プレビューのみ。原稿は変わりません"};
    }

    ux::Edit edit;
    if (name == op::create) edit = ux::Edit::Create;
    else if (name == op::select) edit = ux::Edit::Select;
    else if (name == op::visible) edit = ux::Edit::Visible;
    else if (name == op::lock) edit = ux::Edit::Locked;
    else if (name == op::opacity) edit = ux::Edit::Opacity;
    else return failure(Verdict::Invalid);

    // All validation of row IDs, values and off-selection changes belongs to
    // UX. Workspace also invalidates the affected artwork and tracks unsaved edits.
    const auto result = c.workspace.apply({edit, cmd.expected, cmd.layer, value});
    if (result.verdict != Verdict::Ready) return failure(result.verdict);
    c.target = c.session.document().target();
    if (result.committed) {
        outdated = true;
        if (preview.source == Source::InkPair && selected_index(c.session.document().layers()) == 1)
            preview.clip = false;
    }
    return handled(result.committed);
}

Result LayerPanel::Impl::route(Context& c, const Input& in) {
    const auto e = in.event;
    const bool inside = bounds.contains(e.x,e.y);
    if (!valid(in.origin)) return failure(Verdict::Invalid);
    const bool lost = e.kind == E::Cancel && !in.id && !e.pointer;
    if (press && !lost) {
        if (press->origin != in.origin) return failure(Verdict::Busy);
        if (press->pointer && e.kind != E::Escape &&
            (press->pointer != e.pointer || e.kind == E::Down || e.kind == E::Activate ||
             e.kind == E::Next || e.kind == E::Previous)) return failure(Verdict::Busy);
    }

    // Capture loss must work even after a resize, host modal or revision
    // change. Never cancel the workbench's separate drawing contact.
    if (e.kind == E::Cancel || e.kind == E::Escape) {
        const bool held = press.has_value();
        press.reset();
        return handled(held);
    }
    if (!press && (e.kind == E::Move || e.kind == E::Up))
        return inside || in.id ? handled() : Result{};
    if (const auto v = readiness(c, in.expected); v != Verdict::Ready) {
        press.reset();
        return failure(v);
    }
    if (outdated || shown != in.expected) {
        press.reset();
        return failure(Verdict::Stale);
    }

    if (press && press->pointer) {
        const auto* item = find(press->id);
        if (e.kind == E::Move) {
            if (!item || !press->value) return handled();
            const auto next = slide(item->hit.bounds, e.x);
            const bool changed = next != press->value;
            press->value = next;
            return handled(changed);
        }
        if (e.kind != E::Up) return failure(Verdict::Invalid);
        press.reset();
        if (!item || item->hit.id != in.id || !item->hit.bounds.contains(e.x,e.y))
            return handled(item != nullptr);
        auto cmd = item->command;
        cmd.origin = in.origin;
        if (item->part == Part::Track) cmd.value = slide(item->hit.bounds,e.x);
        auto result = dispatch(c,cmd);
        result.changed = true; // Remove the pressed outline even on a no-op.
        return result;
    }

    if (e.kind == E::Next || e.kind == E::Previous) {
        if (!press || !press->value || (in.id && in.id != press->id)) return {};
        const int pc = workbench::percent(*press->value) + (e.kind == E::Next ? 1 : -1);
        const auto next = workbench::alpha(std::clamp(pc,0,100));
        const bool changed = next != press->value;
        press->value = next;
        return handled(changed);
    }
    if (e.kind == E::Move || e.kind == E::Up) return inside ? handled() : Result{};
    if (e.kind != E::Down && e.kind != E::Activate) return failure(Verdict::Invalid);
    if (e.kind == E::Down && !in.id) {
        if (!inside) return {};
        const bool changed = press.has_value();
        press = Press{0,in.origin,e.pointer,{}};
        return handled(changed);
    }
    const auto* item = find(in.id);
    if (!item || !item->hit.enabled || (e.kind == E::Down && !item->hit.bounds.contains(e.x,e.y)))
        return failure(Verdict::Invalid);
    auto cmd = item->command;
    cmd.origin = in.origin;
    if (e.kind == E::Down) {
        press = Press{in.id,in.origin,e.pointer,{}};
        if (item->part == Part::Track) press->value = slide(item->hit.bounds,e.x);
        return handled(true);
    }
    if (item->part == Part::Track) {
        if (!press) {
            press = Press{in.id,in.origin,{},cmd.value};
            return {true,true,Verdict::Ready,u8"不透明度を 1% ずつ調整。決定で反映、Esc で取消"};
        }
        cmd.value = *press->value;
    }
    const bool closing = press.has_value();
    press.reset();
    auto result = dispatch(c,cmd);
    result.changed |= closing;
    return result;
}

LayerPanel::LayerPanel() : impl_(std::make_unique<Impl>()) {}
LayerPanel::~LayerPanel() = default;
Text LayerPanel::title() const { return u8"レイヤー"; }
Result LayerPanel::route(Context& c, Tools&, const Input& in) { return impl_->route(c,in); }
Result LayerPanel::execute(Context& c, Command cmd) {
    if (impl_->press) return failure(Verdict::Busy);
    return impl_->dispatch(c,cmd);
}
std::optional<Command> LayerPanel::binding(Id id) const {
    if (const auto* item = impl_->find(id); item && !impl_->outdated) return item->command;
    return {};
}
Preview LayerPanel::preview() const { return impl_->preview; }
} // namespace slopigment::studio::dockui::layers

namespace slopigment::studio::dockui {
Ptr make_layers() { return std::make_unique<layers::LayerPanel>(); }
} // namespace slopigment::studio::dockui
