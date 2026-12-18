// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/presets/module.hpp"
#include <algorithm>

namespace assistant {
namespace {
bool is_stock(string_view id) {
    return std::ranges::find(pen_presets::stock_ids, id) != pen_presets::stock_ids.end();
}

Json describe_pen(const pen_presets::Record& entry) {
    const auto& s = entry.settings;
    return Object{{"id",entry.id},{"label",entry.label},{"stock",is_stock(entry.id)},
        {"settings",Object{{"radius",s.radius_px},{"spacing",s.spacing_px},{"stabilization",s.stabilization},
                          {"shape",pen_presets::shape_id(s.shape)},{"grain",s.grain},
                          {"pressureWidth",s.pressure_width},{"pressureOpacity",s.pressure_opacity},
                          {"deposition",pen_presets::deposition_id(s.deposition)},
                          {"wet",s.wet},{"pickup",s.pickup},{"deposit",s.deposit}}}};
}
} // namespace

Json Engine::profile_settings() const {
    auto result = settings();
    result["profile"] = brush_profile_id;
    result["shape"] = pen_presets::shape_id(brush.shape);
    result["grain"] = brush.grain;
    result["pressureWidth"] = pressure_width;
    result["pressureOpacity"] = pressure_opacity;
    result["effectiveSpacing"] = slopigment::WidthDynamics{pressure_width}.spacing(brush);
    // Existing stock results retain their wire shape when paint is at legacy
    // defaults. A custom profile always reports the complete paint state.
    if (!is_stock(brush_profile_id) || brush.deposition != slopigment::Deposition::Uniform
        || brush_pickup || brush_deposit != 65535 || brush_wet) {
        result["deposition"] = pen_presets::deposition_id(brush.deposition);
        result["wet"] = brush_wet;
        result["pickup"] = brush_pickup;
        result["deposit"] = brush_deposit;
    }
    return result;
}

Json Engine::brush_profile(const Json& a) {
    if (route != Route::Idle || doc().drawing() || workspace().drawing()) require_ready(Verdict::Busy);
    auto next = brush;
    auto smooth = stabilization;
    auto width = pressure_width;
    auto opacity = pressure_opacity;
    auto pickup = brush_pickup;
    auto deposit = brush_deposit;
    auto wet = brush_wet;
    auto profile = brush_profile_id;
    const auto* canonical = a.find("id");
    const auto* legacy = a.find("profile");
    if (canonical && legacy)
        fail("unsupported_field","id と profile はどちらか一方だけ指定してください。","args.profile");
    if (const auto* selected = canonical ? canonical : legacy) {
        auto entry = brush_registry.find(selected->str());
        if (!entry)
            fail("unknown_preset","その ID のペンはこのプロセスに登録されていません。","args.id",
                 "brush.presets を確認するか、元の本文を brush.register で登録してください。");
        profile = std::move(entry->id);
        const auto& defaults = entry->settings;
        next = {defaults.radius_px, defaults.spacing_px, false, defaults.shape,
                static_cast<std::uint8_t>(defaults.grain), defaults.deposition};
        smooth = defaults.stabilization;
        width = defaults.pressure_width;
        opacity = defaults.pressure_opacity;
        pickup = defaults.pickup;
        deposit = defaults.deposit;
        wet = defaults.wet;
    }
    next.radius = a.get_int("radius", next.radius);
    next.spacing = a.get_int("spacing", next.spacing);
    smooth = a.get_int("stabilization", smooth);
    next.grain = static_cast<std::uint8_t>(a.get_int("grain", next.grain));
    width = a.get_bool("pressureWidth", width);
    opacity = a.get_bool("pressureOpacity", opacity);
    pickup = a.get_int("pickup", pickup);
    deposit = a.get_int("deposit", deposit);
    wet = a.get_bool("wet", wet);
    if (const auto* value = a.find("shape")) next.shape = pen_presets::parse_shape(value->str()).value();
    if (const auto* value = a.find("deposition"))
        next.deposition = pen_presets::parse_deposition(value->str()).value();
    if (next.spacing > next.radius)
        fail("out_of_range", "間隔は半径以下にしてください。","args.spacing",
             "半径を大きくするか、spacing を明示的に小さくしてください。");
    if (wet && next.builds_up())
        fail("invalid_state","ウェット混色と重ね付きは同時に有効にできません。","args.deposition",
             "wet を false にするか、deposition を uniform にしてください。");

    brush = next;
    brush_profile_id.swap(profile);
    stabilization = smooth;
    pressure_width = width;
    pressure_opacity = opacity;
    brush_pickup = pickup;
    brush_deposit = deposit;
    brush_wet = wet;
    return profile_settings();
}

Json Engine::brush_presets(const Json&) {
    const auto entries = brush_registry.list();
    Array items;
    items.reserve(entries.size());
    for (const auto& entry : entries) items.push_back(describe_pen(entry));
    return Object{{"presets",std::move(items)}};
}

Json Engine::brush_register(const Json& a) {
    // Registration does not touch the document, yet changes the session tool
    // library. Follow the settings gate when a document already exists.
    if (route != Route::Idle || (session && (doc().drawing() || workspace().drawing())))
        require_ready(Verdict::Busy);
    const auto& input = a.at("preset").str();
    if (input.size() > pen_presets::max_bytes)
        fail("out_of_range","プリセットは UTF-8 で 16 KiB までです。","args.preset");
    const auto candidate = pen_presets::parse(input);
    if (!candidate)
        fail("invalid_preset","プリセット本文の形式、版、値域またはキーが不正です。","args.preset",
             "Slopigment の .slpreset 形式に沿った v1〜v3 の JSON 本文を渡してください。");
    auto staged = brush_registry;
    const auto result = staged.register_preset(*candidate);
    using enum pen_presets::RegistrationStatus;
    switch (result.status) {
    case Added:
    case Existing: {
        Json reply = Object{{"added",result.status==Added},{"preset",describe_pen(result.record.value())},
                            {"ignoredColors",candidate->colors.size()}};
        brush_registry = std::move(staged);
        return reply;
    }
    case Invalid:
        fail("invalid_preset","プリセットのブラシ設定が不正です。","args.preset");
    case MissingBrush:
        fail("missing_brush","プリセットにブラシ設定がありません。","args.preset",
             "brush を含む .slpreset を使ってください。色見本はこの操作で登録しません。");
    case Full:
        fail("registry_full","このプロセスのカスタムペン上限に達しました。","args.preset",
             "既存の ID を使うか、新しい単体プロセスを準備してください。");
    case Conflict:
        fail("preset_conflict","同じ ID に異なる元の設定を登録できません。","args.preset");
    }
    throw std::logic_error("unknown preset registration result");
}
} // namespace assistant
