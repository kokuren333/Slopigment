// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "json.hpp"

namespace assistant::schema {
Json object(Object fields = {}, Array required = {}, string_view description = {});
Json record(Object fields, string_view description = {}); // all properties required
Json array(Json item, int min, int max, string_view description = {});
Json integer(int lo, int hi, string_view description = {});
Json counter(std::uint64_t lo, std::uint64_t hi, string_view description = {});
Json boolean(string_view description = {});
Json text(int min = 0, int max = 65536, string_view description = {});
Json choices(Array options, string_view description = {});
Json fallback(Json field, Json value);
Json nullable(Json field);
Json target();
Json region(int edge = 4096, string_view description =
    "文書左上を原点とする px。右端、下端を含まない非空の矩形。");
Json checked(Json arguments, const Json& rule, string path = "args");
} // namespace assistant::schema
