// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "stroke.hpp"
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slopigment::studio::presets {
struct Preset;

// Brush data only. Document, selected layer, foreground, palette, global density,
// and eraser/tool selection are deliberately outside a pen definition.
struct PenSettings {
    int radius_px{}, stabilization{}, pickup{}, deposit{};
    bool wet{}, pressure_width{}, pressure_opacity{true};
    TipShape shape{TipShape::Round};
    int grain{};
    Deposition deposition{Deposition::Uniform};
    int spacing_px{}; // Automatic for stock and .slpreset v1–v3.
    bool operator==(const PenSettings&) const = default;
};

struct StockDefinition {
    std::string_view id;
    std::u8string_view label;
    PenSettings settings;
};

inline constexpr auto stock_catalog = std::to_array<StockDefinition>({
    {"standard", u8"標準",       { 6,  0, 0, 65535, false, false, true, TipShape::Round,  0}},
    {"g",        u8"Gペン",      { 6, 18, 0, 65535, false, true,  true, TipShape::Ink,    0}},
    {"fine",     u8"丸ペン",     { 2, 12, 0, 65535, false, true,  true, TipShape::Ink,    0}},
    {"pencil",   u8"鉛筆",       { 4,  0, 0, 65535, false, false, true, TipShape::Round, 85}},
    {"airbrush", u8"エアブラシ", {18,  0, 0, 65535, false, false, true, TipShape::Soft,   0}},
    {"flat",     u8"平筆",       {12,  0, 0, 65535, false, false, true, TipShape::Flat,   0}}
});

template<class Value>
constexpr auto stock_fields(Value StockDefinition::*member) {
    std::array<Value, stock_catalog.size()> result{};
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = stock_catalog[i].*member;
    return result;
}
inline constexpr auto stock_ids = stock_fields(&StockDefinition::id);
inline constexpr auto stock_labels = stock_fields(&StockDefinition::label);
inline constexpr auto stock = stock_fields(&StockDefinition::settings);

inline constexpr std::array<std::pair<std::string_view, TipShape>, 4> tip_shapes{{
    {"round", TipShape::Round}, {"ink", TipShape::Ink}, {"soft", TipShape::Soft}, {"flat", TipShape::Flat}
}};
inline constexpr std::array<std::pair<std::string_view, Deposition>, 2> deposition_modes{{
    {"uniform", Deposition::Uniform}, {"buildup", Deposition::Buildup}
}};

constexpr std::string_view shape_id(TipShape shape) {
    for (const auto& [name, value] : tip_shapes)
        if (value == shape) return name;
    return {};
}
constexpr std::optional<TipShape> parse_shape(std::string_view name) {
    for (const auto& [id, shape] : tip_shapes)
        if (id == name) return shape;
    return {};
}
constexpr std::string_view deposition_id(Deposition mode) {
    for (const auto& [name, value] : deposition_modes)
        if (value == mode) return name;
    return {};
}
constexpr std::optional<Deposition> parse_deposition(std::string_view name) {
    for (const auto& [id, mode] : deposition_modes)
        if (id == name) return mode;
    return {};
}

inline constexpr std::size_t max_id_bytes = 64;
inline constexpr std::size_t custom_limit = 12;

struct Record {
    std::string id, label;
    PenSettings settings;
    bool operator==(const Record&) const = default;
};
using CustomRecords = std::vector<Record>;

enum class RegistrationStatus { Added, Existing, Invalid, MissingBrush, Full, Conflict };
struct RegistrationResult {
    RegistrationStatus status{RegistrationStatus::Invalid};
    std::optional<Record> record;
};

// Detached canonical entry from validated data. No palette or label in the ID.
// Legacy v1 brushes use the same default pressure assignments on every entry point.
[[nodiscard]] std::optional<Record> registration(const Preset&);

// One bounded session, no disk, networking, or executable fields. Copies share
// immutable records, so a controller can validate and stage a mutation cheaply,
// then publish the entire new state only after its other guards pass.
class PenRegistry {
public:
    [[nodiscard]] RegistrationResult register_preset(const Preset&);
    [[nodiscard]] RegistrationResult register_preset(std::string_view utf8_json);
    [[nodiscard]] std::optional<Record> find(std::string_view id) const;
    [[nodiscard]] std::vector<Record> list() const;
    [[nodiscard]] const CustomRecords& custom() const;

private:
    std::shared_ptr<const CustomRecords> custom_;
};
} // namespace slopigment::studio::presets
