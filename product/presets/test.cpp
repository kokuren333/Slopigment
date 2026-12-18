// SPDX-License-Identifier: Apache-2.0
#include "product/presets/module.hpp"
#include "test_support.hpp"

namespace {
using namespace slopigment::studio::presets;

const std::string brush = R"({"radius_px":1,"stabilization":0,"pickup":65535,"deposit":0,"wet":false})";
const std::string prefix = R"({"version":1,"name":"水彩 春","brush":)";
const std::string palette = R"({"version":1,"name":"夜","colors":["#00aAFF","#000000","#00aAFF"]})";

void valid_presets() {
    const auto b = parse(prefix + brush + "}");
    CHECK(b && b->name == "水彩 春" && b->brush && b->colors.empty());
    CHECK(b->brush->radius_px == 1 && b->brush->stabilization == 0 && !b->brush->wet);
    CHECK(b->brush->pickup == 65535 && b->brush->deposit == 0);
    CHECK(!b->brush->expression);

    const auto p = parse(palette);
    CHECK(p && !p->brush && p->colors.size() == 3);
    CHECK(p->colors[0] == std::array<std::uint8_t, 3>{0, 170, 255});
    CHECK(p->colors[1] == std::array<std::uint8_t, 3>{0, 0, 0});
    CHECK(p->colors[0] == p->colors[2]);

    const auto both = parse(R"({
        "colors":["#fF0001"], "name":"\u7b46 \ud83c\udfa8", "version":1,
        "brush":{"wet":true,"pickup":0,"stabilization":100,"deposit":65535,"radius_px":32}
    })");
    CHECK(both && both->name == "筆 🎨" && both->brush && both->colors.size() == 1);
    CHECK(both->brush->radius_px == 32 && both->brush->stabilization == 100 && both->brush->wet);
    CHECK(both->brush->pickup == 0 && both->brush->deposit == 65535);
    CHECK(both->colors[0] == std::array<std::uint8_t, 3>{255, 0, 1});
    CHECK(parse("\xef\xbb\xbf" + palette + "\r\n"));
}

void expressive_brush() {
    using slopigment::TipShape;
    const std::string v2 = R"({"version":2,"name":"鉛筆","brush":)";
    const std::string base = brush.substr(0, brush.size()-1);
    const std::string fields = R"(,"shape":"round","grain":100,"pressure_width":true,"pressure_opacity":false)";
    const auto all = parse(v2 + base + fields + R"(},"colors":["#aabbcc"]})");
    CHECK(all && all->colors.size() == 1 && all->brush && all->brush->expression);
    const auto& tip = *all->brush->expression;
    CHECK(tip.shape == TipShape::Round && tip.grain == 100);
    CHECK(tip.pressure_width && !tip.pressure_opacity);
    CHECK(tip.deposition == slopigment::Deposition::Uniform);
    const auto check_shape = [&](const char* value, TipShape shape) {
        const auto alternate = parse(v2 + base + R"(,"grain":0,"shape":")" + value +
            R"(","pressure_width":false,"pressure_opacity":true}})");
        CHECK(alternate && alternate->brush && alternate->brush->expression);
        const auto& alt = *alternate->brush->expression;
        CHECK(alt.shape == shape && alt.grain == 0 && !alt.pressure_width && alt.pressure_opacity);
    };
    check_shape("soft", TipShape::Soft);
    check_shape("flat", TipShape::Flat);
    check_shape("ink", TipShape::Ink);
    const auto colors_only = parse(R"({"name":"色","version":2,"colors":["#000000"]})");
    CHECK(colors_only && !colors_only->brush && colors_only->colors.size() == 1);
    CHECK(!parse(prefix + base + fields + "}}")); // No silent extension of v1.
    CHECK(!parse(v2 + brush + "}"));              // No guessing v2 defaults.
    const auto bad_field = [&](std::string_view field, std::string_view replacement) {
        auto changed = fields;
        const auto begin = changed.find(field);
        CHECK(begin != std::string::npos);
        changed.replace(begin, field.size(), replacement);
        CHECK(!parse(v2 + base + changed + R"(},"colors":["#aabbcc"]})"));
    };
    for (const char* bad : {R"("Round")", R"("pencil")", R"("flat ")","null","0"})
        bad_field(R"("round")", bad);
    for (const char* bad : {"-1","101","1.5","true",R"("20")"}) bad_field("100", bad);
    bad_field("true", "1");
    bad_field("false", "0");
    bad_field(R"(,"pressure_width":true)", "");
    bad_field(R"(,"pressure_opacity":false)", "");
    bad_field("pressure_opacity", "pressure_alpha");
    bad_field("grain", "script");
    bad_field("100", R"(1,"grain":0)");
    bad_field("100", R"(1,"asset":"data")");
}

void deposition_modes() {
    using slopigment::Deposition;
    using slopigment::TipShape;
    const std::string_view v3 = R"({"version":3,"name":"グレーズ","brush":{)";
    const std::string fields = R"("radius_px":12,"stabilization":15,"pickup":0,"deposit":65535,"wet":false,)"
        R"("shape":"round","grain":0,"pressure_width":false,"pressure_opacity":true)";
    const auto preset_with = [&](std::string_view extra) {
        return std::string(v3) + fields + std::string(extra) + R"(},"colors":["#886644"]})";
    };
    const auto buildup = parse(preset_with(R"(,"deposition":"buildup")"));
    CHECK(buildup && buildup->brush && buildup->brush->expression && buildup->colors.size() == 1);
    CHECK(buildup->brush->deposit == 65535 && !buildup->brush->wet);
    CHECK(buildup->brush->expression->shape == TipShape::Round);
    CHECK(buildup->brush->expression->deposition == Deposition::Buildup);
    const auto uniform = parse(preset_with(R"(,"deposition":"uniform")"));
    CHECK(uniform && uniform->brush && uniform->brush->expression);
    CHECK(uniform->brush->expression->deposition == Deposition::Uniform);
    const auto make_wet = [](std::string preset) {
        const auto at = preset.find(R"("wet":false)");
        CHECK(at != std::string::npos);
        return preset.replace(at, std::string_view(R"("wet":false)").size(), R"("wet":true)");
    };
    const auto wet = parse(make_wet(preset_with(R"(,"deposition":"uniform")")));
    CHECK(wet && wet->brush && wet->brush->wet);
    CHECK(!parse(make_wet(preset_with(R"(,"deposition":"buildup")"))));
    const auto palette_only = parse(R"({"version":3,"name":"色だけ","colors":["#abcdef"]})");
    CHECK(palette_only && !palette_only->brush && palette_only->colors.size() == 1);
    const auto orphan = parse(R"({"version":3,"name":"n","colors":["#abcdef"],"deposition":"uniform"})");
    CHECK(!orphan);
    for (const char* bad : {"", R"(,"deposition":"Buildup")", R"(,"deposition":"buildup ")",
        R"(,"deposition":"flow")", R"(,"deposition":true)", R"(,"deposition":1)",
        R"(,"deposition":null)", R"(,"deposition":["buildup"])",
        R"(,"deposition":"buildup","deposition":"uniform")",
        R"(,"deposition":"buildup","deposition":"uniform")",
        R"(,"accumulation":"buildup")", R"(,"deposition":"uniform","density_percent":40)"}) {
        CHECK(!parse(preset_with(bad)));
    }
    auto misversioned = preset_with(R"(,"deposition":"buildup")");
    constexpr auto version_field = std::string_view(R"("version":3)");
    const auto version_pos = misversioned.find(version_field);
    CHECK(version_pos != std::string::npos);
    misversioned[version_pos + version_field.size() - 1] = '2';
    CHECK(!parse(misversioned)); // v2 remains a closed schema.
}

void closed_schema() {
    for (const char* input : {
        "", "[]", "{}", "null", R"({"version":1,"name":"n"})",
        R"({"name":"n","colors":["#101010"]})",
        R"({"version":1,"colors":["#101010"]})",
        R"({"version":1,"name":2,"colors":["#101010"]})",
        R"({"version":4,"name":"n","colors":["#101010"]})",
        R"({"version":0,"name":"n","colors":["#101010"]})",
        R"({"version":true,"name":"n","colors":["#101010"]})",
        R"({"version":1.0,"name":"n","colors":["#101010"]})",
        R"({"version":"1","name":"n","colors":["#101010"]})",
        R"({"version":1,"version":1,"name":"n","colors":["#101010"]})",
        R"({"version":1,"name":"n","\u006eame":"m","colors":["#101010"]})",
        R"({"version":1,"name":"n","colors":["#101010"],"script":"run"})",
        R"({"version":1,"name":"n","colors":["#101010"],"brush":null})"
    }) CHECK(!parse(input));
    CHECK(!parse(palette + "x"));
    CHECK(!parse(prefix + brush + R"(,"colors":["#aaaaaa"],"assets":[]})"));
    CHECK(!parse(prefix + brush + R"(,"colors":["#aaaaaa",null]})"));

    const auto bad_field = [](std::string_view field, std::string_view replacement) {
        auto changed = brush;
        const auto begin = changed.find(field);
        CHECK(begin != std::string::npos);
        changed.replace(begin, field.size(), replacement);
        CHECK(!parse(prefix + changed + R"(,"colors":["#aabbcc"]})"));
    };
    for (const char* value : {"0", "33", "1e0", "123456789012345678901", "true"})
        bad_field(R"("radius_px":1)", std::string(R"("radius_px":)") + value);
    bad_field(R"("stabilization":0)", R"("stabilization":101)");
    bad_field(R"("stabilization":0)", R"("stabilization":-1)");
    bad_field(R"("pickup":65535)", R"("pickup":65536)");
    bad_field(R"("pickup":65535)", R"("pickup":-1)");
    bad_field(R"("deposit":0)", R"("deposit":65536)");
    bad_field(R"("deposit":0)", R"("deposit":-1)");
    bad_field("false", "0");
    bad_field("false", R"(false,"url":"no")");
    bad_field("wet", "wetness");
    bad_field("false", R"(false,"wet":true)");
}

void bounds_and_text() {
    auto with_name = [](const std::string& name) {
        return parse(R"({"version":1,"name":")" + name + R"(","colors":["#123456"]})");
    };
    for (const char* bad : {"", " 　", "\xc0\x80", "\xff", R"(\ud801)", R"(a\u0000b)",
                            R"(a\nb)", R"(\u0085)", R"(a\u202e)", R"(a\u2066)", R"(\u200b)"})
        CHECK(!with_name(bad));
    CHECK(with_name(std::string(max_name_bytes, 'n')));
    CHECK(!with_name(std::string(max_name_bytes + 1, 'n')));

    for (const char* bad : {R"([])", R"(null)", R"("#ffffff")", R"(["#FFF"])",
            R"(["#ff0000ff"])", R"(["123456"])", R"(["#gg1122"])", R"(["#12 345"])",
            R"(["#-10000"])", R"(["#00000z"])", R"([123456])"})
        CHECK(!parse(prefix + brush + ",\"colors\":" + bad + "}"));

    std::string many = R"({"version":1,"name":"n","colors":["#ffffff")";
    for (std::size_t i = 1; i < max_colors; ++i) many += R"(,"#123456")";
    CHECK(parse(many + "]}"));
    CHECK(!parse(many + R"(,"#444444"]})"));

    auto full = palette;
    full.resize(max_bytes, ' ');
    CHECK(parse(full));
    CHECK(!parse(full + " "));
    CHECK(!parse("\xef\xbb\xbf" + full));
}
} // namespace

int main() {
    valid_presets();
    expressive_brush();
    deposition_modes();
    closed_schema();
    bounds_and_text();
}
