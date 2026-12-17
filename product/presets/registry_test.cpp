// SPDX-License-Identifier: Apache-2.0
#include "product/presets/module.hpp"
#include "product/presets/registry.hpp"
#include "test_support.hpp"

namespace {
using namespace slopigment;
using namespace slopigment::studio::presets;

const std::string v1 = R"({"version":1,"name":"はじめの筆","brush":{
    "radius_px":8,"stabilization":15,"pickup":0,"deposit":65535,"wet":false}})";
const std::string v2 = R"({"version":2,"name":"同じ設定の別名","brush":{
    "radius_px":8,"stabilization":15,"pickup":0,"deposit":65535,"wet":false,
    "shape":"round","grain":0,"pressure_width":false,"pressure_opacity":true}})";
const std::string v3 = R"({"colors":["#112233"],"name":"色付き","brush":{
    "deposition":"uniform","radius_px":8,"stabilization":15,"pickup":0,"deposit":65535,"wet":false,
    "shape":"round","grain":0,"pressure_width":false,"pressure_opacity":true},"version":3})";
const std::string colors = R"({"version":3,"name":"色だけ","colors":["#112233"]})";

std::string replaced(std::string text, std::string_view before, std::string_view after) {
    const auto at = text.find(before);
    CHECK(at != std::string::npos);
    text.replace(at, before.size(), after);
    return text;
}

void builtins() {
    const PenRegistry registry;
    CHECK(registry.custom().empty());
    const auto choices = registry.list();
    CHECK(choices.size() == 6);
    for (std::size_t i = 0; i < choices.size(); ++i) {
        CHECK(registry.find(stock_ids[i]) == choices[i]);
        CHECK(choices[i].id == stock_ids[i] && choices[i].settings == stock[i]);
        CHECK(valid_name(choices[i].label) && choices[i].settings.spacing_px == 0);
    }
    CHECK(choices[0].label == "標準" && choices[2].label == "丸ペン");
    CHECK(choices[1].settings.shape == TipShape::Ink && choices[1].settings.pressure_width);
    CHECK(choices[3].settings.grain == 85 && choices[4].settings.shape == TipShape::Soft);
    CHECK(choices[5].settings.shape == TipShape::Flat);
    CHECK(!registry.find("G") && !registry.find("../g") && !registry.find(std::string(max_id_bytes+1, 'x')));
}

void canonical() {
    PenRegistry registry;
    const auto first = registry.register_preset(v1);
    CHECK(first.status == RegistrationStatus::Added && first.record);
    CHECK(first.record->id == "user-v1-8-0-15-0-65535-0-0-1-round-0-uniform");
    CHECK(first.record->label == "はじめの筆" && first.record->settings.pressure_opacity);
    CHECK(!first.record->settings.pressure_width && first.record->settings.grain == 0);
    CHECK(registry.find(first.record->id) == first.record);
    CHECK(registry.list().size() == stock.size()+1);

    for (const auto& same : {v1, v2, v3, "\xef\xbb\xbf" + v3 + "\r\n"}) {
        const auto seen = registry.register_preset(same);
        CHECK(seen.status == RegistrationStatus::Existing && seen.record == first.record);
    }
    PenRegistry another;
    const auto original = another.register_preset(v3);
    CHECK(original.status == RegistrationStatus::Added && original.record);
    CHECK(original.record->id == first.record->id && original.record->settings == first.record->settings);
    CHECK(original.record->label == "色付き"); // Only display uses the first name in this session.
    CHECK(registry.custom().size() == 1 && another.custom().size() == 1);

    // One changed field must always produce a different ID, without touching the saved original.
    for (const auto& changed : {
        replaced(v3, "\"radius_px\":8", "\"radius_px\":9"),
        replaced(v3, "\"stabilization\":15", "\"stabilization\":16"),
        replaced(v3, "\"pickup\":0", "\"pickup\":1"),
        replaced(v3, "\"deposit\":65535", "\"deposit\":65534"),
        replaced(v3, "\"wet\":false", "\"wet\":true"),
        replaced(v3, "\"shape\":\"round\"", "\"shape\":\"flat\""),
        replaced(v3, "\"grain\":0", "\"grain\":25"),
        replaced(v3, "\"pressure_width\":false", "\"pressure_width\":true"),
        replaced(v3, "\"pressure_opacity\":true", "\"pressure_opacity\":false"),
        replaced(v3, "\"uniform\"", "\"buildup\"")}) {
        const auto result = registry.register_preset(changed);
        CHECK(result.status == RegistrationStatus::Added && result.record);
        CHECK(result.record->id != first.record->id && result.record->id.size() <= max_id_bytes);
    }
    CHECK(registry.find(first.record->id) == first.record);
}

void validation_and_transactions() {
    PenRegistry registry;
    auto original = registry.register_preset(v3);
    CHECK(original.record);
    const auto initial = registry.list();
    auto staged = registry;
    CHECK(staged.register_preset(replaced(v3, "\"uniform\"", "\"buildup\"")).status == RegistrationStatus::Added);
    CHECK(staged.custom().size() == 2 && registry.list() == initial);

    CHECK(registry.register_preset(colors).status == RegistrationStatus::MissingBrush);
    CHECK(registry.register_preset(std::string(max_bytes+1, ' ')).status == RegistrationStatus::Invalid);
    CHECK(registry.register_preset(replaced(v3, "\"uniform\"", "\"script\"")).status == RegistrationStatus::Invalid);
    const auto wet = replaced(v3, "\"wet\":false", "\"wet\":true");
    CHECK(registry.register_preset(replaced(wet, "\"uniform\"", "\"buildup\"")).status == RegistrationStatus::Invalid);
    auto data = parse(v3);
    CHECK(data && data->brush && data->brush->expression);
    auto bad = *data;
    bad.brush->expression->shape = static_cast<TipShape>(255);
    CHECK(registry.register_preset(bad).status == RegistrationStatus::Invalid);
    bad = *data;
    bad.name = "\xff";
    CHECK(registry.register_preset(bad).status == RegistrationStatus::Invalid);
    CHECK(registry.list() == initial);

    for (std::size_t i = 1; i < custom_limit; ++i) {
        data->brush->expression->grain = static_cast<int>(i);
        CHECK(registry.register_preset(*data).status == RegistrationStatus::Added);
    }
    const auto full = registry.list();
    CHECK(full.size() == stock.size()+custom_limit);
    data->brush->expression->grain = static_cast<int>(custom_limit);
    CHECK(registry.register_preset(*data).status == RegistrationStatus::Full);
    CHECK(registry.register_preset(v1).status == RegistrationStatus::Existing);
    CHECK(registry.list() == full && registry.find(original.record->id) == original.record);
}
} // namespace

int main() {
    builtins();
    canonical();
    validation_and_transactions();
}
