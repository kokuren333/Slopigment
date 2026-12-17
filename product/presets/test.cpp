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

void closed_schema() {
    for (const char* input : {
        "", "[]", "{}", "null", R"({"version":1,"name":"n"})",
        R"({"name":"n","colors":["#101010"]})",
        R"({"version":1,"colors":["#101010"]})",
        R"({"version":1,"name":2,"colors":["#101010"]})",
        R"({"version":2,"name":"n","colors":["#101010"]})",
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
    closed_schema();
    bounds_and_text();
}
