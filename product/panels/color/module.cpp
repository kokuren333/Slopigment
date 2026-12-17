// SPDX-License-Identifier: Apache-2.0
#include "product/panels/color/detail.hpp"
#include <algorithm>
#include <type_traits>

namespace slopigment::studio::dockui {

Ptr make_color() { return std::make_unique<picker::ColorPanel>(); }

namespace picker {
namespace detail {
Verdict check(const Context& c, const Tools& tools, Target expected) {
    const auto& doc = c.session.document();
    const auto ink = tools.foreground;
    if (&c.workspace.session() != &c.session || ink.r > ink.a || ink.g > ink.a || ink.b > ink.a)
        return Verdict::Invalid;
    const auto context = check_proposal(doc.target(), c.target, false);
    if (context != Verdict::Ready) return context;
    return check_proposal(doc.target(), expected, c.busy || doc.drawing() ||
                          c.session.workspace().drawing() || c.workspace.captured() ||
                          c.workspace.pending().has_value() || c.workspace.menu() != 0);
}

// HSV lives in the picker, on straight encoded sRGB. Round only the final channels.
Srgba8 rgb(Hsv t, int alpha) {
    const int sector = t.h / 600 % 6;
    const int f = t.h % 600;
    const auto channel = [&](int fall) {
        const auto scaled = 255LL * t.v * (600000 - t.s * fall);
        return static_cast<std::uint8_t>((scaled + 300000000) / 600000000);
    };
    const auto hi = channel(0), lo = channel(600), mid = channel(sector % 2 ? f : 600 - f);
    const auto a = static_cast<std::uint8_t>(alpha);
    switch (sector) {
    case 0: return {hi, mid, lo, a};
    case 1: return {mid, hi, lo, a};
    case 2: return {lo, hi, mid, a};
    case 3: return {lo, mid, hi, a};
    case 4: return {mid, lo, hi, a};
    default: return {hi, lo, mid, a};
    }
}

Hsv hsv(Srgba8 p, int fallback_hue) {
    const int hi = std::max({p.r, p.g, p.b}), lo = std::min({p.r, p.g, p.b});
    const int delta = hi - lo, v = (hi * 1000 + 127) / 255;
    if (!delta) return {fallback_hue, 0, v};
    const int turn = hi == p.r ? p.g - p.b :
                     hi == p.g ? 2 * delta + p.b - p.r : 4 * delta + p.r - p.g;
    return {((turn + 6 * delta) * 600 + delta / 2) / delta % 3600,
            (delta * 1000 + hi / 2) / hi, v};
}

Rgba16 linear_ink(Srgba8 p, std::uint16_t alpha) {
    if (alpha == p.a * 257) return color::from_srgb8(p);
    // A host may supply finer opacity than the byte control. Keep it on HSV edits.
    p.a = 255;
    return color::mix_swatches({}, color::from_srgb8(p), alpha);
}

Rgba16 rescale(Rgba16 source, std::uint16_t alpha) {
    if (!source.a) return {};
    const auto scale = [&](std::uint16_t c) {
        return static_cast<std::uint16_t>((std::uint32_t(c) * alpha + source.a / 2u) / source.a);
    };
    return {scale(source.r), scale(source.g), scale(source.b), alpha};
}

Rgba16 with_opacity(const Swatch& item, std::uint8_t alpha) {
    if (item.source) return rescale(*item.source, static_cast<std::uint16_t>(alpha * 257));
    auto p = item.srgb;
    p.a = alpha;
    return color::from_srgb8(p);
}

int position(int coordinate, int start, int count, int maximum) {
    if (count <= 1) return 0;
    const auto offset = std::clamp<std::int64_t>(std::int64_t(coordinate) - start, 0, count - 1);
    return static_cast<int>((offset * maximum + (count - 1) / 2) / (count - 1));
}

std::array<Patch, 5> papers(const State& state) {
    constexpr Rgba16 white{65535, 65535, 65535, 65535};
    const auto current = state.current.ink, previous = state.previous.ink;
    return {{{white, current},
             {color::from_srgb8({216, 144, 108, 255}), current},
             {color::from_srgb8({108, 180, 216, 255}), current},
             {color::source_over(previous, white), current},
             {color::source_over(current, white), previous}}};
}
} // namespace detail

namespace {
using color::Rgba16;
using color::Srgba8;
using E = surface::Event;

bool valid(Origin origin) {
    return origin == Origin::Human || origin == Origin::Assistant || origin == Origin::Automation;
}

Result reject(Verdict v) {
    return {true, false, v, v == Verdict::Busy ? u8"操作が終わってから色を変更してください" :
                            v == Verdict::Stale ? u8"対象が変わりました。色を再確認してください" :
                            u8"色の指定を確認してください"};
}

Swatch imported(Rgba16 ink, int fallback_hue) {
    auto p = color::to_srgb8(ink);
    if (ink.a && !p.a) {
        // The byte export correctly erases RGB when alpha rounds to zero.
        // Recover a visible editing reference from the nonzero 16-bit source.
        p = color::to_srgb8(detail::rescale(ink, 65535));
        p.a = 0;
    }
    Swatch result{detail::hsv(p, fallback_hue), p, ink};
    if (color::from_srgb8(p) != ink) result.source = ink;
    return result;
}

// All value changes, including provisional drags, use this same pure calculation.
std::optional<Swatch> choice(const State& state, const Command& command) {
    return std::visit([&](auto change) -> std::optional<Swatch> {
        using T = decltype(change);
        const auto& old = state.current;
        const auto byte = [](int n) { return n >= 0 && n <= 255; };
        if constexpr (std::is_same_v<T, Inspect>) return old;
        if constexpr (std::is_same_v<T, Swap>) return state.previous;
        if constexpr (std::is_same_v<T, Set>) {
            if (!byte(change.r) || !byte(change.g) || !byte(change.b) || !byte(change.a)) return {};
            const Srgba8 p{static_cast<std::uint8_t>(change.r), static_cast<std::uint8_t>(change.g),
                           static_cast<std::uint8_t>(change.b), static_cast<std::uint8_t>(change.a)};
            return Swatch{detail::hsv(p, old.hsv.h), p, color::from_srgb8(p)};
        }
        if constexpr (std::is_same_v<T, Opacity>) {
            if (!byte(change.a)) return {};
            auto p = old.srgb;
            p.a = static_cast<std::uint8_t>(change.a);
            return Swatch{old.hsv, p, detail::with_opacity(old, p.a), old.source};
        }
        Hsv t = old.hsv;
        if constexpr (std::is_same_v<T, Hue>) t.h = change.h;
        if constexpr (std::is_same_v<T, SV> || std::is_same_v<T, Saturation>) t.s = change.s;
        if constexpr (std::is_same_v<T, SV> || std::is_same_v<T, Value>) t.v = change.v;
        if (t.h < 0 || t.h > 3600 || t.s < 0 || t.s > 1000 || t.v < 0 || t.v > 1000) return {};
        const auto p = detail::rgb(t, old.srgb.a);
        if (p == old.srgb) return Swatch{t, p, old.ink, old.source};
        return Swatch{t, p, detail::linear_ink(p, old.ink.a)};
    }, command);
}

Command at(Id id, surface::Rect box, surface::Input e) {
    const auto x = [&](int n) { return detail::position(e.x, box.x, box.width, n); };
    const auto y = [&](int n) { return detail::position(e.y, box.y, box.height, n); };
    switch (id) {
    case Plane: return SV{x(1000), 1000 - y(1000)};
    case HueStrip: return Hue{y(3600)};
    case AlphaStrip: return Opacity{x(255)};
    case SaturationTrack: return Saturation{x(1000)};
    case ValueTrack: return Value{x(1000)};
    case Previous: return Swap{};
    }
    return Inspect{};
}

Command activate(Id id, const Swatch& current) {
    const auto step = [](int t) { return t == 1000 ? 0 : std::min(1000, t + 100); };
    switch (id) {
    case Plane: return SV{1000, 1000};
    case HueStrip: return Hue{(current.hsv.h + 150) % 3600};
    case AlphaStrip: {
        // Compare the actual ink, including values that export to byte alpha zero.
        if (!current.ink.a) return Opacity{255};
        for (int i = 9; i > 0; --i) {
            const int a = (i * 255 + 5) / 10;
            if (a * 257 < current.ink.a) return Opacity{a};
        }
        return Opacity{0};
    }
    case SaturationTrack: return Saturation{step(current.hsv.s)};
    case ValueTrack: return Value{step(current.hsv.v)};
    case Previous: return Swap{};
    }
    return Inspect{};
}
} // namespace

void ColorPanel::sync(Rgba16 ink) {
    if (initialized_ && state_.current.ink == ink) return;
    constexpr Rgba16 white{65535, 65535, 65535, 65535}, black{0, 0, 0, 65535};
    state_.previous = initialized_ ? state_.current : imported(ink == white ? black : white, 0);
    state_.current = initialized_ && !ink.a ? *choice(state_, Opacity{0})
                                           : imported(ink, state_.current.hsv.h);
    initialized_ = true;
}

Result ColorPanel::commit(Tools& tools, const Command& command) {
    const auto next = choice(state_, command);
    if (!next) return reject(Verdict::Invalid);
    return apply(tools, *next, std::holds_alternative<Swap>(command));
}

Result ColorPanel::select_preset(Tools& tools, surface::Id id) {
    const auto index = id - FirstPreset;
    if (!tools.palette || index >= tools.palette->size()) return reject(Verdict::Invalid);
    const auto rgb = (*tools.palette)[index];
    // A preset specifies RGB only: never round a host's finer alpha to a byte.
    const auto& old = state_.current;
    const Srgba8 p{static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8),
                   static_cast<std::uint8_t>(rgb), old.srgb.a};
    return apply(tools, {detail::hsv(p, old.hsv.h), p, detail::linear_ink(p, old.ink.a)}, false);
}

Result ColorPanel::apply(Tools& tools, const Swatch& next, bool swap) {
    if (next == state_.current) return {true, false, Verdict::Ready, {}};
    // Moving hue on a neutral or editing the hidden choice at alpha zero
    // should not discard the last distinct painted color.
    if (next.ink != state_.current.ink || swap) state_.previous = state_.current;
    state_.current = next;
    tools.foreground = next.ink;
    return {true, true, Verdict::Ready, {}};
}

Reply ColorPanel::execute(const Context& c, Tools& tools, Origin origin, Target expected,
                          const Command& command) {
    if (!valid(origin)) return {reject(Verdict::Invalid), {}};
    const auto verdict = detail::check(c, tools, expected);
    if (verdict != Verdict::Ready) return {reject(verdict), {}};
    if (drag_) return {reject(Verdict::Busy), {}};
    sync(tools.foreground);
    auto result = commit(tools, command);
    return {result, result.verdict == Verdict::Ready ? state_ : State{}};
}

Result ColorPanel::route(Context& c, Tools& tools, const Input& input) {
    const auto e = input.event;
    if (!valid(input.origin)) return reject(Verdict::Invalid);
    if (e.kind == E::Cancel || e.kind == E::Escape) {
        if (!drag_) return {};
        // A surface-wide capture loss has neither a pointer nor a control ID.
        const bool lost = !e.pointer && !input.id;
        if ((e.kind == E::Cancel && !lost && e.pointer != drag_->pointer) ||
            (input.origin != drag_->origin && input.origin != Origin::Human))
            return reject(Verdict::Busy);
        drag_.reset();
        return {true, true, Verdict::Ready, {}};
    }
    if (drag_) {
        if ((e.kind != E::Move && e.kind != E::Up) ||
            e.pointer != drag_->pointer || input.origin != drag_->origin)
            return reject(Verdict::Busy);
        const auto verdict = detail::check(c, tools, input.expected);
        if (verdict != Verdict::Ready || drag_->target != input.expected ||
            state_.current.ink != tools.foreground || displayed_palette_ != tools.palette) {
            drag_.reset();
            auto error = reject(verdict == Verdict::Ready ? Verdict::Stale : verdict);
            error.changed = true; // discard the visible preview
            return error;
        }
        const auto id = drag_->id;
        const auto box = drag_->bounds;
        const bool button = id == Previous || id >= FirstPreset;
        if (e.kind == E::Move) {
            if (button) return {true, false, Verdict::Ready, {}};
            const auto picked = *choice(state_, at(id, box, e));
            const bool changed = picked != drag_->preview;
            drag_->preview = picked;
            return {true, changed, Verdict::Ready, {}};
        }
        drag_.reset();
        // Release clears the pressed indicator even on a no-op or a missed button.
        if (button && !box.contains(e.x, e.y)) return {true, true, Verdict::Ready, {}};
        auto result = id >= FirstPreset ? select_preset(tools, id) : commit(tools, at(id, box, e));
        result.changed = true;
        return result;
    }
    if (e.kind != E::Down && e.kind != E::Activate) return {};
    if (!input.id) return {};
    if (input.id >= hits_.size() || !hits_[input.id].visible()) return reject(Verdict::Invalid);
    const auto id = static_cast<Id>(input.id);
    const auto box = hits_[input.id];
    if (e.kind == E::Down && !box.contains(e.x, e.y)) return reject(Verdict::Invalid);
    const auto verdict = detail::check(c, tools, input.expected);
    if (verdict != Verdict::Ready) return reject(verdict);
    if (displayed_ != input.expected || state_.current.ink != tools.foreground ||
        displayed_palette_ != tools.palette) return reject(Verdict::Stale);
    if (e.kind == E::Activate) {
        if (id >= FirstPreset) return select_preset(tools, id);
        return execute(c, tools, input.origin, input.expected, activate(id, state_.current)).result;
    }

    const auto preview = id == Previous || id >= FirstPreset ? state_.current
                                                            : *choice(state_, at(id, box, e));
    drag_ = Drag{id, e.pointer, input.origin, input.expected, box, preview};
    return {true, true, Verdict::Ready, {}};
}
} // namespace picker
} // namespace slopigment::studio::dockui
