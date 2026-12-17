// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/presets/registry.hpp"

namespace slopigment::studio::dockui::brush_panel {
using presets::PenSettings;
using presets::stock;
inline constexpr auto file_slot = stock.size();

// Session-local working copies. IDs identify immutable originals. An edit
// neither changes that ID nor modifies the imported file or another pen.
struct PenBank {
    std::size_t active{}, browse{};
    presets::PenRegistry registry;
    std::array<PenSettings, stock.size()> edited = stock;
    std::array<std::optional<PenSettings>, presets::custom_limit> custom_edits{};

    [[nodiscard]] const presets::Record* candidate() const {
        const auto& records = registry.custom();
        return browse < records.size() ? &records[browse] : nullptr;
    }

    [[nodiscard]] std::string_view active_id() const {
        if (active < stock.size()) return presets::stock_ids[active];
        const auto& records = registry.custom();
        return active-file_slot < records.size() ? std::string_view(records[active-file_slot].id) :
                                                  std::string_view{};
    }

    [[nodiscard]] std::optional<PenSettings> original() const {
        if (active < stock.size()) return stock[active];
        const auto& records = registry.custom();
        if (active-file_slot >= records.size()) return {};
        return records[active-file_slot].settings;
    }

    [[nodiscard]] bool scroll(bool forward) {
        const auto n = registry.custom().size();
        if (n < 2) return false;
        browse = (browse + (forward ? 1 : n-1)) % n;
        return true;
    }

    [[nodiscard]] std::optional<PenSettings> choose(std::size_t index, PenSettings before, bool reset) {
        const auto& records = registry.custom();
        if (index >= file_slot + records.size()) return {};
        if (active < stock.size()) edited[active] = before;
        else if (active-file_slot < records.size()) custom_edits[active-file_slot] = before;
        active = index;
        if (index < stock.size()) return reset ? stock[index] : edited[index];
        browse = index - file_slot;
        const auto& factory = records[browse].settings;
        return reset ? factory : custom_edits[browse].value_or(factory);
    }

    [[nodiscard]] std::optional<PenSettings> choose(std::string_view id, PenSettings before) {
        const auto& records = registry.custom();
        for (std::size_t i=0; i<records.size(); ++i)
            if (records[i].id == id) return choose(file_slot+i, before, false);
        return {};
    }
};
} // namespace slopigment::studio::dockui::brush_panel
