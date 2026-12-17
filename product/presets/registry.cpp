// SPDX-License-Identifier: Apache-2.0
#include "product/presets/registry.hpp"
#include "product/presets/module.hpp"
#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace slopigment::studio::presets {
namespace {
bool valid(const PenSettings& p) {
    return p.radius_px >= 1 && p.radius_px <= 32 &&
        p.spacing_px >= 0 && p.spacing_px <= p.radius_px &&
        p.stabilization >= 0 && p.stabilization <= 100 && p.grain >= 0 && p.grain <= 100 &&
        p.pickup >= 0 && p.pickup <= 65535 && p.deposit >= 0 && p.deposit <= 65535 &&
        !shape_id(p.shape).empty() && !deposition_id(p.deposition).empty() &&
        (!p.wet || p.deposition != Deposition::Buildup);
}

// A full, injective encoding; no truncated hash, host endianness, locale,
// floating point, name, file path, registration order or process state.
std::string user_id(const PenSettings& p) {
    std::string id = "user-v1";
    id.reserve(max_id_bytes);
    const auto append = [&](std::string_view value) {
        id.push_back('-');
        id.append(value);
    };
    const auto decimal = [&](int value) {
        std::array<char, 11> bytes{};
        const auto [end, ec] = std::to_chars(bytes.data(), bytes.data()+bytes.size(), value);
        if (ec != std::errc{}) throw std::logic_error("invalid pen ID component");
        append(std::string_view(bytes.data(), static_cast<std::size_t>(end-bytes.data())));
    };
    decimal(p.radius_px);
    decimal(p.spacing_px);
    decimal(p.stabilization);
    decimal(p.pickup);
    decimal(p.deposit);
    decimal(p.wet);
    decimal(p.pressure_width);
    decimal(p.pressure_opacity);
    append(shape_id(p.shape));
    decimal(p.grain);
    append(deposition_id(p.deposition));
    if (id.size() > max_id_bytes) throw std::logic_error("pen ID too long");
    return id;
}

Record built_in(std::size_t i) {
    const auto& [id, label, settings] = stock_catalog[i];
    return {std::string(id), std::string(reinterpret_cast<const char*>(label.data()), label.size()), settings};
}
} // namespace

std::optional<Record> registration(const Preset& preset) {
    if (!preset.brush || !valid_name(preset.name)) return {};
    const auto& b = *preset.brush;
    PenSettings p{b.radius_px, b.stabilization, b.pickup, b.deposit, b.wet};
    if (const auto& expression = b.expression) {
        p.shape = expression->shape;
        p.grain = expression->grain;
        p.pressure_width = expression->pressure_width;
        p.pressure_opacity = expression->pressure_opacity;
        p.deposition = expression->deposition;
    }
    if (!valid(p)) return {};
    return Record{user_id(p), preset.name, p};
}

const CustomRecords& PenRegistry::custom() const {
    static const CustomRecords empty;
    return custom_ ? *custom_ : empty;
}

std::optional<Record> PenRegistry::find(std::string_view id) const {
    if (id.empty() || id.size() > max_id_bytes) return {};
    const auto builtin = std::ranges::find(stock_ids, id);
    if (builtin != stock_ids.end()) return built_in(static_cast<std::size_t>(builtin-stock_ids.begin()));
    const auto found = std::ranges::find_if(custom(), [&](const Record& p) { return id == p.id; });
    if (found == custom().end()) return {};
    return *found;
}

std::vector<Record> PenRegistry::list() const {
    std::vector<Record> result;
    result.reserve(stock.size()+custom().size());
    for (std::size_t i = 0; i < stock.size(); ++i) result.push_back(built_in(i));
    result.insert(result.end(), custom().begin(), custom().end());
    return result;
}

RegistrationResult PenRegistry::register_preset(const Preset& preset) {
    if (!preset.brush) return {RegistrationStatus::MissingBrush, {}};
    auto candidate = registration(preset);
    if (!candidate) return {};
    if (auto present = find(candidate->id)) {
        if (present->settings != candidate->settings) return {RegistrationStatus::Conflict, {}};
        return {RegistrationStatus::Existing, std::move(present)};
    }
    if (custom().size() == custom_limit) return {RegistrationStatus::Full, {}};
    auto next = std::make_shared<CustomRecords>(custom());
    next->push_back(*candidate);
    custom_ = std::move(next);
    return {RegistrationStatus::Added, std::move(candidate)};
}

RegistrationResult PenRegistry::register_preset(std::string_view utf8_json) {
    const auto preset = parse(utf8_json);
    return preset ? register_preset(*preset) : RegistrationResult{};
}
} // namespace slopigment::studio::presets
