// SPDX-License-Identifier: Apache-2.0
#include "schema.hpp"
#include <algorithm>
#include <limits>

namespace assistant::schema {
namespace {
Json described(Object spec, string_view description) {
    if (!description.empty()) spec.emplace("description",description);
    return spec;
}
}

Json object(Object fields, Array required, string_view description) {
    return described({{"type","object"},{"properties",std::move(fields)},
        {"required",std::move(required)},{"additionalProperties",false}},description);
}
Json record(Object fields, string_view description) {
    Array required;
    for (const auto& field : fields) required.emplace_back(field.first);
    return object(std::move(fields),std::move(required),description);
}
Json array(Json item, int min, int max, string_view description) {
    return described({{"type","array"},{"minItems",min},{"maxItems",max},
                      {"items",std::move(item)}},description);
}
Json integer(int lo, int hi, string_view description) {
    return described({{"type","integer"},{"minimum",lo},{"maximum",hi}},description);
}
Json counter(std::uint64_t lo, std::uint64_t hi, string_view description) {
    return described({{"type","integer"},{"minimum",lo},{"maximum",hi}},description);
}
Json boolean(string_view description) {
    return described({{"type","boolean"}},description);
}
Json text(int min, int max, string_view description) {
    return described({{"type","string"},{"minLength",min},{"maxLength",max}},description);
}
Json choices(Array options, string_view description) {
    return described({{"type","string"},{"enum",std::move(options)}},description);
}
Json fallback(Json field, Json value) {
    field["default"] = std::move(value);
    return field;
}
Json nullable(Json field) {
    field["type"] = Array{field.at("type"),"null"};
    return field;
}
Json target() {
    return record({{"document",counter(1,UINT64_MAX)},{"revision",counter(0,UINT64_MAX)},
                   {"layer",counter(1,UINT64_MAX)}},"文書 ID、版、選択中の描画層 ID。三つとも一致が必要。");
}
Json region(int edge, string_view description) {
    return record({{"left",integer(0,edge-1)},{"top",integer(0,edge-1)},
                   {"right",integer(1,edge)},{"bottom",integer(1,edge)}},description);
}

namespace {
void validate(Json& j, const Json& rule, const string& path) {
    const auto& types = rule.at("type");
    if (types.array() && j.null()) return;
    const auto& type = types.array() ? types.list().front().str() : types.str();
    auto wrong = [&] { fail("invalid_type", "必要な型は " + type + " です。",path); };
    auto range = [&] { fail("out_of_range","値または個数が許容範囲外です。",path); };
    if (type == "object") {
        if (!j.object()) wrong();
        const auto& fields = rule.at("properties");
        for (auto& [key,v] : j.obj()) {
            auto f = fields.find(key);
            if (!f) fail("unsupported_field", "この項目には対応していません。",
                         path + (key.size() <= 128 ? "." + key : ".[long key]"));
            validate(v,*f,path + "." + key);
        }
        for (const auto& key : rule.at("required").list()) {
            if (!j.has(key.str())) fail("missing_field","必須の項目がありません。",path+"."+key.str());
        }
        for (const auto& [key,f] : fields.obj()) {
            if (const auto* d = f.find("default"); d && !j.has(key)) j[key] = *d;
        }
    } else if (type == "array") {
        if (!j.array()) wrong();
        if (j.list().size() < rule.at("minItems").u64() || j.list().size() > rule.at("maxItems").u64())
            range();
        std::size_t index = 0;
        for (auto& v : j.list()) validate(v,rule.at("items"),path+"["+std::to_string(index++)+"]");
    } else if (type == "integer") {
        if (!j.integer()) wrong();
        const auto lo = rule.at("minimum").i64();
        try {
            if (lo < 0) {
                const auto n = j.i64();
                if (n < lo || n > rule.at("maximum").i64()) range();
            } else {
                const auto n = j.u64();
                if (n < static_cast<std::uint64_t>(lo) || n > rule.at("maximum").u64()) range();
            }
        } catch (const Failure&) { range(); }
    } else if (type == "boolean") {
        if (!j.boolean()) wrong();
    } else if (type == "string") {
        if (!j.text()) wrong();
        if (auto options = rule.find("enum")) {
            if (std::ranges::find(options->list(),j) == options->list().end())
                fail("unsupported_value","列挙にない値には対応していません。",path);
        } else {
            const auto n = std::count_if(j.str().begin(),j.str().end(),
                                         [](unsigned char c) { return (c & 0xc0) != 0x80; });
            if (n < rule.at("minLength").as_int() || n > rule.at("maxLength").as_int()) range();
        }
    } else throw std::logic_error("unknown schema type");
}
}
Json checked(Json arguments, const Json& rule, string path) {
    validate(arguments,rule,path);
    return arguments;
}
} // namespace assistant::schema
